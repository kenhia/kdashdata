# kdashdata architecture

> Contract v0 — sprint 001. Decisions carry `CD-n` ids; open questions carry
> `OQ-n` ids. Cite them from sprint records and sibling repos.

## The shape of the system

Three LVGL dashboards consume homelab data feeds over Redis:

| Dashboard | Runs on | Arch | Role |
|---|---|---|---|
| kpidash | rpi53 (Pi 5) | aarch64 | Fleet KPI wall — also hosts the central Redis |
| kdeskdash | rpidash2 (Pi 5, dev desk), rpidash3 (Pi 4, work desk) | aarch64 | Multi-mode desk panels |
| ~~kstudiodash~~ | ~~kstudio (Surface Studio)~~ | x86_64 | **Retired** 2026-10-20 — kstudio left the homelab (WI 3986). Its mentions in the decisions below are history. |

The rpidash3 (work-desk) kdeskdash instance participates in the shared feeds
but is otherwise out of kdashdata's scope.

Publishers (kpidash-client daemons, Claude Code hooks, kvscf, apt-temps…)
live in their own repos. kdashdata owns the **contracts** they write against,
the **shared C consumer library** the dashboards link (sprint 002+), and the
thin **Rust/Python publisher wrappers** they write through (sprint 003+).
Nothing in this repo runs as a service.

## CD-1 — Topology: one central Redis + per-dashboard local Redis

- **Shared / cross-dashboard data** lives on the **central Redis**:
  `rpi53:6379`, AUTH required. It has been the de facto hub since kpidash
  001; this makes it policy.
- **Dashboard-specific state** (mode persistence, game scores, device
  control) lives on a Redis **local to that dashboard's host**
  (`127.0.0.1:6379`), in that dashboard's own namespace.
- **No distributed Redis, no replication, no cluster.** A homelab does not
  have that problem; the failure mode is "central Redis unreachable", and the
  answer is CD-6 (degrade, don't block), not more Redis.

One exception remains, by design, and it is now half the size it was: the
**work** pair's kvscf family stays off-central, because kwork cannot reach
central (CD-8, as amended in sprint 014 — the dev pair's half moved). The
Claude-activity family was the other and no longer is — it completed its move
to the central Redis in sprint 005 (CD-7).

## CD-2 — Auth: one fleet password, `REDISCLI_AUTH` is the contract

A single shared password covers every Redis in the dashboard fleet,
registered in **krot** (`rpi53-redis-password`; krot #1293 tracks the
consumer list). Processes receive it via the **`REDISCLI_AUTH`** environment
variable — that is the contract; a client that takes the password any other
way is divergent (known case: the Windows kpidash-client reads an inline
config field — kpidashclient-win #1294).

Secrets never go through khlenv (CD-4) and never appear in payloads, keys,
or this repo.

OQ-2 tracks a possible Redis ACL split (write-capable `publisher` /
read-only `dashboard` users — two krot entries, least privilege without
password sprawl). Until then: one password, `default` user.

## CD-3 — No big-bang renames

Contract v0 documents today's keys **as they are** (`kpidash:client:*` and
friends stay). New shared feeds land under the `kdash:` namespace
([rules](../contracts/rules.md)); grandfathered families migrate
opportunistically, one at a time, each migration recorded in the
[registry](../contracts/registry.md). A reader must never break because a
writer was upgraded first, or vice versa.

## CD-4 — Endpoint discovery through khlenv

khlenv is the homelab's config resolver (`KEY.<host>.<app>` → `KEY.<host>`
→ `KEY`); kpidash-client already resolves its endpoint through it on every
connect, with `[redis] host` in local config as an explicit override and an
explicit khlenv null meaning "deliberately no endpoint".

kdashdata adopts that model fleet-wide:

- **`KDASH_CENTRAL_REDIS`** — `host:port` of the central Redis. New stem;
  all new consumers and publishers use it.
- **`KPIDASH_REDIS`** — legacy alias for the same endpoint (app
  `kpidash-client`); stays until its publishers migrate (CD-3).
- **`KDASH_CLAUDE_REDIS`** — `host:port` of the `claude:*` family's home
  (sprint 003). Answers `rpi53:6379` since the CD-7 cutover. That flip was the
  whole reason the stem exists, and it stays a *distinct* stem afterwards
  rather than collapsing into `KDASH_CENTRAL_REDIS`: the family keeps its own
  address, so it can move again without a publisher host being touched.
- **Local Redis needs no discovery** — it is `127.0.0.1:6379` by definition;
  per-app env overrides (e.g. `KDESKDASH_REDIS_HOST`) stay as-is.
- Feed families not on the central Redis keep their per-app env
  configuration. `kvscf:*` is the only one left, and CD-8 settles it
  permanently rather than pending anything.

Resolution rules inherited from the kpidash-client implementation: resolve
on **every** connect (a moved Redis is picked up within one loop interval);
local config override wins outright; khlenv never holds the password (CD-2).

The library's resolution order, as implemented in sprint 002: explicit
`$KDASH_CENTRAL_REDIS` in the environment, then khlenv's new stem, then —
**on a 404 miss only** — khlenv's legacy alias, then the historical default
`rpi53:6379` when khlenv itself cannot be reached. A `204` at either stem is
an explicit null and stops the walk: "deliberately no endpoint" is an answer,
not a reason to fall back further.

Both central stems are seeded in the khlenv store (k-homelab
`khlenv/store.yml`) and resolve to `rpi53:6379` as of 2026-08-31 — the new one
added in sprint 002, after that sprint measured it missing and every consumer
reaching the endpoint through the legacy alias. **If the central Redis moves,
both entries move together**, and the legacy one retires only when
kpidash-client's publishers have migrated (CD-3). `KDASH_CLAUDE_REDIS` was
seeded in sprint 003 at `rpidash2:6380` and flipped to `rpi53:6379` by the CD-7
cutover; sprint 006 gave it its first C consumer, so it is no longer a stem
with only writers.

**One walk, parameterized by stem** (sprint 006). The library resolves any
stem through `kdash_resolve_endpoint(&stem, ...)`, where a `kdash_stem_t`
carries the walk's two optional steps — the legacy alias and the compiled-in
fallback — as *data* rather than as branches. `kdash_resolve_central()` is that
call with `KDASH_STEM_CENTRAL` and keeps its name because every kpidash reader
already uses it. This is the C spelling of the `Stem` the Rust and Python
publishers have carried since sprint 003, and three implementations of one walk
agreeing is worth more than three that each hardcode their own.

A connection handle names its stem (`kdash_conn_opts_t.stem`, NULL meaning
central), so `claude:*` is read on a handle opened at `&KDASH_STEM_CLAUDE`.
**Both stems answer `rpi53:6379` today and are still resolved separately**: a
reader that took the shortcut would pass every test now and be wrong on the day
the family moves, which is the one thing the two stems exist to prevent.

**A compiled-in default is a reader's privilege, not a writer's.** The
`rpi53:6379` fallback exists because a dashboard with a stale-but-plausible
endpoint still renders, and a dashboard with none does not. A publisher's
arithmetic is the opposite: a misdirected write is a convincing record in the
Redis nobody is reading, and it looks like success from both ends. So the
central stem keeps its default for everyone, and `KDASH_CLAUDE_REDIS` — the
stem whose value is *changing* — has none: a publisher that cannot resolve it
drops the write and says so.

That asymmetry outlived the cutover, and it now applies to readers too. The
claude stem's `fallback` is NULL, so a resolve that finds nothing returns
`KDASH_EP_UNRESOLVED` rather than a guess: a panel rendering confident rows out
of the Redis nobody is writing to is a worse answer than one rendering
"unavailable" (CD-6). The central stem keeps its default, because "the central
Redis has always been at `rpi53:6379`" is still true and still useful.

## CD-5 — Consumers are read-only

Dashboards read feeds; they do not write to homelab services. The narrow
exceptions are dashboard-owned keys: their own local-Redis state, and
command/ack keys a feed family explicitly defines for them (e.g. kpidash's
status-ack). A dashboard never writes another family's keys.

## CD-6 — Degrade, don't block

An unreachable Redis is a degraded render, never a hung or dead dashboard:
lazy connect, bounded timeouts, swallowed failures surfaced as an
"unavailable" indicator, stale data rendered as stale. Published status is
trusted only while fresh (the kdeskdash claude-feed ladder — fresh → idle →
stale — is the model). This lands in the shared C library once (sprint 002)
instead of in three dashboards.

## CD-7 — `claude:*` migrates to the central Redis, as a korg program

The Claude-activity family is genuinely fleet-shared and will move from its
interim home (`rpidash2:6380`) to the central Redis. The move is **not a
single-sprint change** — the blast radius spans the publisher hooks and
statusline on every fleet host, kdeskdash env on both devices, AUTH coverage
for every writer, and feed freshness through the cutover — so it runs as a
**korg program**, with its gates and slices decided when the program is
proposed. Until that program completes, `rpidash2:6380` remains the family's
sanctioned interim home, and the family's schemas land with the move (or
sooner if a new consumer needs them).

The program was korg:1755 and it is **complete**. Four slices:

| slice | what it did |
|---|---|
| kdashdata 003 | publisher wrappers, the `KDASH_CLAUDE_REDIS` stem, CD-12's auth route |
| kdashdata 004 | `kdash-pub` distribution — store publish, fleet install (CD-13) |
| kdeskdash 031 | publisher cutover to a dual-write window, both readers repointed |
| kdashdata 005 | this close-out: old home retired, registry flipped, schemas landed |

What slice 1 bought was the *shape* of the cutover — the publishers stopped
being a fleet of hardcoded endpoints and became one khlenv store edit. Two
facts measured there set the size of the rest: `claude-pub.sh` carried a
hardcoded `192.168.1.144:6380` and sent **no AUTH at all**, and the central
Redis requires it. Repointing without CD-12 in place would not have degraded —
it would have silently published nothing.

Three things the program learned that outlive it:

- **A dual-write window is the cheap way to cut a feed over.** Publishers
  wrote both homes while readers moved one at a time, so no step in the
  sequence had a failure mode worse than "the new home is empty".
- **Pinning host and port does not pin a credential.** Repointing `claude:*`
  at an authenticated Redis gave kdeskdash's kvscf handle a password by
  inheritance, and a Redis with no password configured answers AUTH with an
  *error*. CD-8's warning could not have caught it: it said pin host and port,
  and host and port were pinned. Fixed in kdeskdash `6817457`, and generalised
  there as `a-fallback-outlives-the-sameness-that-justified-it.md`.
- **A pinned-version recipe is a second place a cutover lives.** k-homelab
  pins `kdeskdash_publisher_version` deliberately rather than following the
  store's `latest`, so publishing was never enough — until the pin moved, the
  next `bin/apply` would have reverted both managed hosts and silently stopped
  the dual-write.

## CD-8 — `kvscf:*` stays with its workstation pair — amended: the dev pair's half moves to central

kvscf data is symbiotic between the app running on a workstation (cleo, kwork)
and the desk dashboard sitting in front of that workstation's keyboard
(rpidash2, rpidash3): a direct data **and control** exchange within one desk
pair, not fleet-shared state. The original decision followed from that shape —
each pair keeps its own endpoint, and the nudge channel's auth token and the
pair-local scoping are features of it rather than debt.

**Amended, sprint 014** (Ken, 2026-09-20; inventory on korg WI 2479 comments
2649/2650, program korg:2935). The *shape* argument survives; the *topology*
conclusion does not, because it was buying pair-local scoping at the price of
a Redis server per pair. The fleet is going to two Redis servers, and this
family splits cleanly along the line that actually matters — which machine can
reach central:

- **The dev pair moves.** `kvscf:*:cleo`, the `kvscf:focus:cleo` channel
  included, moves to the central Redis. The keys are already host-scoped
  (`instances`, `edge`, `apps`, `launcher`, `focus` all end in `<host>`), so
  nothing collides, and both cleo and rpidash2 already hold the central
  password.
- **The work pair does not, and will not.** kwork is LAN-only and MS-managed:
  it cannot reach central, and the fleet password must not be typed onto it.
  `rpidash3:6380` keeps its own instance and its own password — not a
  leftover, but the second of the fleet's two Redis servers.

The family stays **grandfathered** (CD-3): same keys, same shapes, same
`kvscf:` namespace, a different home for one pair's half of it. What changes is
configuration — the panels' `KDESKDASH_KVSCF_REDIS_HOST/PORT` pin, explicit on
both panels since kdeskdash 031, which is what makes this a config edit rather
than a contract break.

**Three costs, accepted with the decision rather than discovered after it.**

- **The home desk launcher now depends on rpi53 being up.** A pair whose Redis
  sat on the panel itself could not have an outage the pair survived; now it
  can. The panel degrades rather than blocking (CD-6), and the desk keeps
  working without it.
- **The pairing token's audience widens from two machines to every holder of
  the fleet password.** `kvscf:focus:<host>` carries the token in its payload,
  so on central anyone who can `SUBSCRIBE` can read it and then publish a focus
  or launch command to cleo. This is the one cost with no topology answer:
  keeping the nudge channel on `rpidash2:6380` would mean keeping
  `rpidash2:6380`, which is the whole thing the program exists to retire. The
  answer is at the token level — korg WI 2479's per-host pairing tokens in the
  secrets store, which is what makes this one rotatable — and at the ACL level
  (OQ-2, and CD-23). What bounds it today: a launcher button carries a stable
  `key` and no command line, so the executable mapping stays on cleo and
  rewriting the published grid changes only what the panel draws.
- **The pair-local Redis *was* the scoping.** Both panels discover with `SCAN
  kvscf:instances:*` and friends, which returned one workstation's keys because
  only one workstation wrote to that instance. On central the key's host
  segment is the only scoping left, so the panel's pair host becomes
  **configuration, not discovery**. That is a consumer obligation, written down
  here because this is the page the consumer slice reads.

## CD-9 — Two dependencies, and no more: hiredis (system) + cJSON (vendored)

The shared C library (sprint 002) is where this repo stopped being
dependency-free, so the budget is stated rather than discovered:

- **hiredis — a system dependency.** Debian ships it (`libhiredis-dev`) on
  every architecture the dashboards run, both dashboards already link it,
  and vendoring a Redis client to avoid a package that is already installed
  everywhere would be the wrong trade. Found with **CMake config first,
  pkg-config as the fallback** — the fallback is not decoration: the aarch64
  sysroot ships `hiredis.pc` and no CMake config, so it is the path every
  cross build actually takes.
- **cJSON — vendored, in `lib/cjson/`.** Payloads are JSON, so something has
  to parse them; vendoring one MIT file pair keeps the cross build needing
  nothing in the sysroot but hiredis, and it is the same copy at the same
  version kdeskdash already carries. Vendored verbatim — never edited.

Anything further needs a decision here first. In particular, the library
speaks khlenv's HTTP protocol directly rather than taking libcurl for one
unencrypted GET (see CD-4); a resolver whose whole debugging story is
`curl -i` does not justify a dependency.

## CD-10 — The library is a pure core plus a thin I/O shell — amended: one test-only seam in the shell (sprint 016)

The consumer library splits in two, and the split is load-bearing rather
than tidy:

- **Pure core** — key grammar, both freshness models, the five payload
  parsers. No Redis, no sockets, no ambient clock (`now` is always a
  parameter). It builds and tests on any host with a C compiler and
  nothing installed.
- **I/O shell** — endpoint discovery, the connection handle, the typed
  readers. Thin by construction: it fetches bytes and hands them to the
  core.

This is the kdeskdash `claude_feed.c` / `claude_redis.c` split, promoted to
a rule, and it is what makes the repo's gate honest: the logic that is
actually easy to get wrong — a key that should have been skipped, a required
field that should have rejected a record, a staleness boundary — is all
unit-testable with no Redis, no network, and no hardware. What is left
untested by `just check` is the socket code, which is verified live against
the real fleet (`just dump`).

The library has **no rendering of any kind** and never will: no LVGL, no
layout, no colours. Three dashboards with three different screens share a
data model, not a look.

### Amended, sprint 016 — the I/O shell gets one seam, for one contract

"What is left untested by `just check` is the socket code" was the deliberate
trade above, and for three sprints it quietly covered something it should not
have. Sprint 009 gave the counted readers — `kdash_services()`,
`kdash_apttemps()`, `kdash_claude_sessions()` — a contract with real
consequences:

> `-1` means the read did not complete. `out` is zeroed and `*skipped` is 0.
> A non-negative return is a **complete** list.

That rule is the whole reason those readers were rewritten: a partial list is
indistinguishable from a complete one at the call site, and on every panel
that consumes these feeds the missing rows render as absent *things* —
services that are not running, zones whose sensor died, sessions that ended.
It is CD-18's argument one layer down.

And **nothing could exercise it.** Triggering it means losing the endpoint
between the SCAN and one of the per-key reads that follow; against the live
fleet that means killing a service three dashboards read, and `just check`
runs no Redis at all. So it was enforced by inspection plus a live
no-regression run, and the next person to touch those loops had no way to find
out they had broken the failure path (WI 2246).

So: `src/kdash_feed.c`'s Redis calls go through four function pointers
(`src/kdash_feed_internal.h`), and `tests/test_feed.c` swaps them for a fake
that answers from a table and fails the Nth read on demand. **This is a
narrowing of the rule above, not an exception to it**, and the boundary is
what keeps it honest:

- **One unit.** `kdash_conn.c` — the connect, the backoff, the timeouts — is
  untouched and still verified live. The seam covers the reader loops, which
  is where the contract lives.
- **Nothing public.** The seam is not in `include/kdash/`, so a dashboard
  links exactly the API it linked before. The real implementation is installed
  at load with no initialisation call, so a consumer that never hears of it
  gets hiredis.
- **Not a mock framework.** Four pointers, one fake, one suite. The pure
  core's tests remain the bulk of the gate, and the answer to "should this be
  testable?" for any *other* piece of the shell is still CD-10's original one:
  verify it live.

The alternative considered and rejected was a RESP-speaking fake Redis over a
unix socket, which would have bought the whole class rather than this one
contract — and cost an M-sized test server that is itself untested. The seam
is S, and it is the option that puts the `-1` rule inside `just check`.

**It paid for itself on the first run.** Writing the tests found that both
kpidash readers and `kdash_claude_sessions()` returned `-1` from the
*SCAN-failure* path without zeroing `out` — half of a contract the header
already stated in full, and worst in `kdash_claude_sessions()`, which parses
each key straight into `out` as the SCAN yields it and so could leave rows
carrying a host and a sid and no payload at all. Repaired in the same sprint,
and now covered.

## CD-11 — Publisher wrappers: two languages, one derivation, and they take the khlenv client

The publish side is `publishers/` — a Rust crate with a CLI, and a Python
package. Two languages because the publishers are two shapes, and the split is
by *latency*, not by taste:

- **Python** for daemon publishers (kpidash-client and friends): they already
  run an interpreter, they publish on a loop, and 100 ms of import cost is
  amortised over a process lifetime.
- **Rust, as a CLI** for shell publishers on a hot path — Claude Code hooks
  and statuslines, which fire on every prompt and every tool call. Measured on
  kai: a full publish costs **18 ms** through `kdash-pub` and **102 ms**
  through the Python package; `--version` alone costs 0.4 ms against 64 ms of
  import. That gap is the reason the CD-7 cutover vehicle is an exec, not an
  import.

**Both take the khlenv client rather than speaking its HTTP.** The C library
had no choice (CD-9: there is no C client, and libcurl for one unencrypted GET
was the worse trade). Rust and Python both have one, shipped by the khlenv repo
precisely so consumers do not re-derive it — and the endpoint precedence it
implements (`/etc/khlenv/endpoint`, `$KHLENV_ENDPOINT`, HKCU/HKLM on Windows)
plus the cache-file failover are a **cross-client contract** the two clients
pin together. A third implementation would be a third answer to "where is
khlenv", which is the one question that must have one.

The cost is stated rather than discovered: `khlenv-client` is a **git**
dependency on a private repo, so a first `cargo build` needs network and git
credentials for it. `just check-docs` stays free of that on purpose.

Dependency budget, publish side: Rust takes `khlenv-client`, `redis` and
`serde_json`; Python takes `khlenv` and `redis`. Argument parsing in the CLI is
hand-rolled — seven verbs and five flags do not justify a framework on a binary
that is exec'd once per tool call.

**CD-10's split applies here too**, and does more work than it does for the
reader. The key grammar, the `ts` rule, the env-file shape and CD-4's branching
are pure in both languages, which is what lets the Python half be gated with
**stdlib only** on a host where neither `redis` nor `khlenv` is installed. The
socket half is verified live instead (`just pub-endpoint`, the self-test).

The wrappers do **not** schedule, retry, or cap. A publisher owns its cadence
and its cap (rules.md); a wrapper that retried behind a hook's back would turn
a fire-and-forget into an unbounded stall.

## CD-12 — `REDISCLI_AUTH` reaches hook contexts through an env file

CD-2 says the password travels in `REDISCLI_AUTH`. What sprint 003 measured is
that *nothing delivers it* outside a systemd unit:

- Daemons get it from `EnvironmentFile=~/.config/kpidash-client/redis-auth.env`
  (0600) — the WI-255 fix, applied fleet-wide.
- `~/.kconfidential/api_tokens.fish` loads inside `config.fish`'s
  `status is-interactive` block, so it reaches **only an interactive fish
  session started by hand** — no ssh, no systemd, no agent.
- A Claude Code hook inherits neither. Measured on kai: `REDISCLI_AUTH` is
  UNSET in the Claude Code process and under `bash -lc`. `~/.claude/settings.json`
  has no `env` block, and putting a password in one would be worse than the
  gap.

`claude-pub.sh` works today only because `rpidash2:6380` is unauthenticated —
which is exactly why the CD-7 repoint cannot happen before this is settled.

**The convention**: when `REDISCLI_AUTH` is unset, a publisher reads it from an
env file holding the same variable. Same variable, same value; a delivery
mechanism, not a second contract, and no new secret is minted.

Sprint 003 shipped that as an explicit override plus two per-user files —
`$KDASH_AUTH_FILE`, then `~/.config/kdash/redis-auth.env`, then
`~/.config/kpidash-client/redis-auth.env`, all 0600 — which is what made CD-12
work on day one with no new file anywhere: the kpidash-client file was already
on every reporting host and already on krot's `rpi53-redis-password` consumer
list (krot #1293).

**[CD-19](#cd-19--the-per-host-secrets-file-comes-first-and-the-mode-policy-travels-with-the-candidate)
supersedes the ordering and the mode rule**: the fleet's own per-host file comes
first, and the per-user files are deprecated behind it. Everything below about
*why* an env file at all, and about the three properties, still holds.

Two properties that are load-bearing rather than tidy:

- **A secret file that cannot be trusted is refused, not used.** The August
  2026 rotation missed the consumers whose copy lived in a different shape;
  a publisher that quietly used a 0644 secret would hide the same class of
  fault. Refusing is noisy in exactly the right place. (CD-19 says what
  "cannot be trusted" means for each kind of file — it is not one threshold.)
- **No password is still a valid answer.** "Found nothing" must connect anyway
  rather than error. Only a file that exists and cannot be trusted is fatal.
- **"I have a password" and "this server wants one" are different questions.**
  Measured against the interim claude home while building the wrappers: sending
  AUTH to a Redis with none configured is an *error*
  (`ERR AUTH <password> called without any password configured`), not a
  no-op — so a publisher that finds a password and always sends it cannot write
  to `rpidash2:6380` at all. The wrappers therefore carry an explicit opt-out
  (`--no-auth` / `without_auth()` / `authenticate=False`), which is what lets
  **one** publisher serve the CD-7 dual-write window across an unauthenticated
  and an authenticated endpoint. Explicit rather than a
  retry-without-password fallback: a silent retry would turn a *wrong*
  password into a connection that succeeds and then fails NOAUTH on every
  command, which is a worse failure than the one it papered over.

Both wrappers implement this; a future non-wrapper publisher that needs the
password in a hook context follows the same order or it is divergent.

**The C consumer library deliberately does not.** `libkdash` reads
`getenv("REDISCLI_AUTH")` and nothing else (`include/kdash/kdash_endpoint.h`,
`src/kdash_conn.c`): every consumer of it is a dashboard running as a systemd
unit, which is precisely the context `EnvironmentFile=` *does* reach. Giving it
a file-walking chain would add a filesystem read, a permissions policy and a
second answer to "where is the password" to a library whose whole design is a
pure core plus a thin I/O shell (CD-10), for a context that does not exist. A
dashboard that needs the per-host file gets it through its unit, which is each
dashboard repo's own slice of program korg:2440.

## CD-13 — `kdash-pub` ships through the package store, to fixed absolute paths — amended: darwin-arm64, built on a woken kimac (sprint 017)

Sprint 003 built the CLI and stopped there, so for one sprint `kdash-pub`
existed only as `publishers/rust/target/release/kdash-pub` in this checkout on
kai. That is not a distribution, and the CD-7 cutover (which needs the binary
on **kai, kubs0 and cleo**) could not start. This decision closes it, and
takes nothing new: the fleet settled binary distribution in kpolice sprint 003
and the krcmd rollout — package store on kubsdb, `knarr` for Linux, a
store-resolving PowerShell installer for cleo.

**One version, two artifacts.** `just publish` builds the Linux binary and the
`x86_64-pc-windows-gnu` cross-build from one checkout and publishes both under
one `kpkg` version and one `SHA256SUMS`. Never two versions: a fleet that
resolves `latest` differently per platform is a fleet that drifts. The
cross-compile is available because `kdash-pub` is pure Rust — the lockfile
carries no `-sys` crate, and `winreg`/`windows-sys` need the mingw linker and
nothing else — so cleo builds nothing.

**The stamp and the store label are one fact.** `build.rs` emits
`0.1.0-<describe> (<date>)` and `--version` prints it verbatim; `just publish`
re-reads the built binary and publishes under exactly that second field, and
knarr's confirm step re-reads the *installed* binary the same way. A
`0.1.0 (abc1234)` shape would fail that confirm on a perfectly good install.
A `dirty` or `unknown` stamp is refused at publish: a published version must
name a commit someone can check out. Off `main`, `--no-latest` — a branch
commit vanishes at squash-merge, so a branch build may exist to prove a path
but must never be what the fleet resolves.

**The install paths are a contract, not a convenience:**

| host | path | installed by |
|---|---|---|
| kai, kubs0 | `/usr/local/bin/kdash-pub` | `knarr deploy` (`just deploy`) |
| cleo | `C:\tools\bin\kdash-pub.exe` | `knarr deploy --host-windows` (`just deploy`) |
| komarchy | `/usr/local/bin/kdash-pub` | `knarr deploy --host-optional` (`just deploy`) |

Until sprint 018 cleo and komarchy each had a stand-in — a store-resolving
`scripts/install-cleo.ps1` behind `just deploy-cleo`, and `just deploy-komarchy`
behind an ssh probe in `just deploy-all` — because knarr could reach neither.
knarr 0.5 grew both features (knarr WI 1763 and WI 2680), so the stand-ins are
gone and the four hosts are one `just deploy`.

CD-12 is the reason. A Claude Code hook context inherits neither an
interactive shell's environment nor its `PATH`, so the hook scripts that will
call this binary exec it by absolute path — `/c/tools/bin/kdash-pub.exe` under
Git Bash on cleo. Moving either path is a change to those hooks.

A private per-user copy beside each hook script was considered and rejected
during the CD-7 program: it would bypass the store, so a `just publish` +
`just deploy` upgrade would never reach the hooks, recreating stale-binary
drift in a per-user form invisible to knarr and kmuster.

**Verify by naming the hosts.** `just deploy` covers all four, and the
verification names kai, kubs0, cleo and komarchy explicitly rather than
iterating whatever the runner reached — that is precisely how kpolice sprint
002 left cleo on a commit that no longer existed for a whole sprint.

### komarchy is a publisher host that is normally asleep (sprint 011; folded into `deploy`, sprint 018)

komarchy is the fourth host and it arrived late, having been missed entirely by
the CD-7 program: it ran `0.1.0-7fe2c87` from 2026-09-02 to 2026-09-15 while
the rest of the fleet moved to `83e5795`, because it was in no deploy target
at all. The mechanism was never in doubt — k-homelab's `claude-hooks` recipe
already calls `kdash-pub` its unmanaged prerequisite, "installed by
`knarr deploy kdash-pub`, because the binary belongs to the repo that owns it"
— so the Sep 2 hand install was a stopgap and this is the correction.

**It is not in `just deploy`'s host list, and that is knarr's constraint.**
komarchy is `availability: intermittent`: the lid is closed most of the time,
and `No route to host` is its expected answer rather than a fault. knarr
already handles two thirds of that correctly — a fleet deploy is not a
transaction, so an unreachable host costs the others nothing, and the
aggregate names the host rather than dropping it. What it has no way to say is
that a host may be *absent without failing the run*: measured 2026-09-15,
`--host kai,no-such-host --dry-run` installs kai cleanly and still exits **3**
with `ok: false`. In a shared list that makes the everyday `just deploy` fail
on most days for a reason that is not a problem, and a deploy command whose
exit code is routinely wrong is one whose exit code stops being read.

So komarchy gets `just deploy-komarchy`, and `just deploy-all` runs it last
behind an `ssh -o BatchMode=yes -o ConnectTimeout=5` probe. The probe is what
keeps **asleep** and **broken** apart, and both halves matter: if komarchy
answers, its deploy runs and any failure is fatal exactly like kai's; if it
does not, the skip is *printed*, because a host quietly missing from a fleet
deploy is the one outcome `deploy-all` exists to prevent. The probe runs from
the host doing the deploying — a reachability check run anywhere else measures
that machine's route, not komarchy's availability.

This is a recipe standing in for a knarr feature, the same shape as
`scripts/install-cleo.ps1`. **korg 2680** asks knarr for an allowed-absent
host; when it lands, komarchy folds back into `deploy`'s list and both the
extra recipe and the probe go away.

**Sprint 018: it landed, and they have.** knarr's `--host-optional komarchy`
is the probe moved to where it belongs. An unanswering host is reported
`skipped` with a reason, the aggregate stays `ok: true`, and the run exits 0.
A host that answers and then fails is an ordinary failure. A host key or auth
refusal is a failure too, not an excused absence, because knarr allowlists
only measured network-level absence. So asleep and broken stay apart exactly as
the probe kept them. komarchy is in `just deploy`'s one call, and the everyday
deploy prints a SKIPPED line on the days the lid is shut. That was ruled the
intended end state (korg WI 3094, comment 2910): a sleeping laptop named is
information, not noise. If the line turns out to annoy rather than inform,
that item is where to say so.

### darwin-arm64 is built natively on kimac, which is woken rather than skipped (sprint 017)

kimac (M1, macOS 27) is the fleet's first Mac, and k-homelab's claude-hooks and
copilot-hooks need `kdash-pub` there. Ken ruled on 2026-09-22 (k-homelab WI
3123, decision 3a) that the store gains Mac builds **built natively on
kimac**. Cross-compiling to `aarch64-apple-darwin` from Linux needs Apple's SDK
(osxcross), and that was rejected. So `just publish` now produces **three
artifacts under one version**: `kdash-pub-x86_64-linux`,
`kdash-pub-x86_64-windows.exe`, and `kdash-pub-arm64-darwin`. The last is the
name knarr 0.6.0 asks for when it deploys by the target's platform
(`uname -m`-`uname -s`, lowercased, on the Mac). kpkg needed no change: it
refuses only a same-named file, and rewrites `SHA256SUMS` over the whole
directory.

**How the build reaches the Mac without a checkout or a credential.**
`scripts/build-darwin.sh` sends kimac a `git bundle` of the full history plus
a `cargo vendor` tree. The bundle lets `build.rs` derive the stamp from real
git objects. The vendor tree lets the build run `--offline`, which matters
because kimac holds no credential for the private khlenv repo (CD-11).
`scripts/build-darwin-remote.sh` runs on the Mac under `/bin/bash` 3.2. It
builds, checks that the binary's own stamp equals the label the publishing host
computed, and only then hands the binary back. The stamp and the label stay one
fact across the third platform, just as they are across the first two.

**A sleeping Mac is woken, not skipped.** The proposal's rule 2 was
originally "a sleeping kimac is skipped with an advisory". The Wake-on-LAN
test then PASSed (a magic packet from kai wakes kimac within a second), and Ken
ruled on 2026-09-23 to build the wake path instead (korg:3146 comment 2973).
The wake is a **dark** wake, which falls back to sleep about 28 s later, so the
order matters:

1. send the magic packet from kai, which shares kimac's LAN segment
   (Tailscale cannot carry a broadcast), and give it 5 s alone;
2. ssh with a retry loop and a 20 s ConnectTimeout;
3. on the first answer, run `caffeinate -u -t 2`, which promotes the dark wake
   to a full wake;
4. run the build under `caffeinate -i -s`, which holds idle *and* system sleep
   off for exactly as long as the build process lives, with nothing detached
   left behind.

**What the forced-sleep acceptance showed.** kimac's `pmset -g log` from the
sprint 017 runs shows a real `Sleep` entry each time, then a dark wake
promoted to `FullWake … due to HID Activity` by `caffeinate -u`, then a
`caffeinate -is` PreventSystemSleep that covered the whole build and was
released when the build exited. ssh never dropped. **The packet is
best-effort.** It woke a deep-idle kimac at +1 s on 2026-09-23. From a Mac
seconds into re-sleep after a maintenance wake, it woke nothing, and the ssh
probe's own traffic (`Enet.Service`) did the waking. "Wake, then build" does
not care which of the two woke the Mac, and the overseer ruled it that way
(korg:3146 comment 3003).

**Three outcomes, kept apart**, in the same shape as the komarchy deploy's
asleep-versus-broken split:

- **Could not be woken** (exit 3 from the script): `publish` ships linux and
  windows, prints `darwin: skipped, kimac unreachable`, and names the
  catch-up. A sleeping Mac never blocks a publish, which keeps rule 2's intent.
- **Woke, then failed**: this is a fault, and nothing uploads. A dropped ssh
  session mid-build (ssh exit 255) is reported as the hold not holding.
- **Built**: all three go up in one `kpkg artifact` call.

`just publish-darwin <version>` is the catch-up. It checks that the checkout
builds exactly `<version>`, adds only the darwin file to the existing store
directory, and passes `--no-latest`, so the pointer never moves. Unlike
`publish`, an unwakeable Mac is a failure there, because asking for darwin by
name means you believe it can be reached.

**Rule 1 (Ken): a darwin build is made only for tools that a macOS recipe
uses.** `kdash-pub` qualifies. This decision does not make "every artifact
gets a Mac build" the store's default.

## CD-14 — `kdash-pub`'s read verbs are a publisher's, and absence is an answer — amended: `get` and `scan` (sprint 015)

Sprint 003 drew the boundary as "no reading": the consumer side is `libkdash`,
and that stays true for *consumption*. The data model, the freshness ladder and
the skip-a-bad-record discipline live in the C library, and a second copy of
them in Rust would be a second contract to keep in step.

But a publisher has a read that is not consumption. `claude:limits` is one
shared key with writers on several hosts, and a poll writer must not publish
over a fresher observation — so it reads `updated_at` back before writing.
kdeskdash sprint 031 left that as the last hand-rolled RESP request over
`/dev/tcp`, aimed at the unauthenticated interim home because that was the only
endpoint bash could reach without re-deriving CD-12's auth rules. Correct for
the dual-write window, and wrong the moment the stem flipped to an
authenticated Redis (korg:1769).

The alternative was re-hand-rolling AUTH in bash, including the
refuse-a-group-readable-file rule — precisely what CD-11 built the CLI to stop.
So `kdash-pub` gained `hget <key> <field>`, on the binary that already has
khlenv resolution, CD-12 auth, the key grammar and the connection code. The
read was the small part.

The boundary that replaces "no reading":

- **One field, no model.** No decoding, no freshness verdict, no notion of a
  record — it returns bytes.
- **The same key grammar,** through the same choke point as every write. A key
  no reader will parse is not one a publisher may ask about either.
- **The same exit codes.** 0 with the value; 0 with *nothing* on stdout when
  the field is absent, because a missing field is an answer and not a fault;
  2 for delivery failure. `--best-effort` therefore degrades a read to
  "unknown" exactly as it degrades a write to "dropped", and a caller keeps one
  error convention across both.
- **Not a consumer API.** Anything that wants a *feed* — sessions, a staleness
  decision, anything rendered — uses `libkdash`. A second read verb needs a
  reason of the same shape: a publisher that cannot write correctly without it.

The Python wrapper does not have this and does not need it; it gains one when
something it publishes needs a guard, on the same evidence-first footing as the
rest of this repo's wrapper surface.

### Amended, sprint 015 — `get` and `scan`, and the Python wrapper gets both

The clause above asked for "a reason of the same shape: a publisher that
cannot write correctly without it", and `kdash:stale:{host}:{deployer}`
(CD-18) supplied two of them. That feed is a **read-modify-write**: `since`
must be read back and carried unchanged across every later skip, because a
writer that restamps it turns "stale for three weeks" into "stale for an
hour" — a failure that looks exactly like working code. And its identities are
in the **key**, so "which deployers have skipped this host" is a question
about key names, not values.

Without the verbs, every such writer dropped to `redis-cli` for the one read
and had to re-derive the khlenv stem lookup and the CD-12 credential order to
get there. Two copies existed (agent-skills, k-homelab) and had **already
drifted**: k-homelab's `kdash_auth` never tried `/etc/khomelab/secrets.env`,
which `kdash-pub` has tried since CD-19, and worked only because the
deprecated per-user file still existed. "Copied in shape" did not survive the
first change to the order — which is the whole argument sprint 003 made on the
write side and was upheld for.

**`get <key>`** — one STRING key. **`scan <pattern>`** — every matching key.
Both in the Rust CLI and, this time, in the Python wrapper too, on the
evidence the clause asked for: kmon's nightly (korg:2213) reads
`kdash:stale:{host}:*` and is Python.

**Absence is a distinct answer, and that is the whole design.** `hget`
collapses "absent field" and "absent key" into one empty answer because Redis
does not distinguish them and the `claude:limits` guard does not care. `get`
cannot: for a **presence-owned** feed absence is the only all-clear (CD-18),
so a caller that cannot tell `None` from `""` cannot implement the contract.
Hence a different exit convention for the new verbs, and it is a deliberate
divergence rather than an oversight:

| code | `get <key>` | `scan <pattern>` | `hget` (unchanged) |
|---|---|---|---|
| 0 | present — value on stdout | answered — one key per line, possibly none | present, or absent with no output |
| 1 | **absent** — nothing on stdout | (not used) | the command was wrong |
| 2 | could not ask: unreachable, auth failed, **or the command was refused** | same | delivery failed |

`hget` has no code meaning "absent", so 1 is free there for a bad command.
`get` needs 1 for absent, so a refused command moves to 2 — where it is true,
because no answer came back either way. `scan` follows `get` so the two new
verbs read alike; its empty answer is exit 0, because "no keys matched" is
complete rather than missing. This is the same three-outcome shape as
`just published` (present / absent / could-not-ask), deliberately, so one
idiom covers both.

**`--best-effort` does not apply to `get` or `scan`.** It exists so a dead
Redis cannot fail a hook, and it works on `hget` because 0-with-no-output
already means "unknown" there. On `get` it would spell "I could not ask" the
same as "present and empty"; on `scan`, the same as "no keys matched". These
verbs are guards whose entire job is refusing to guess, and a caller that read
an unreachable Redis as "absent" would restamp `since`. The general rule this
is one instance of: **an empty result and a suppressed failure are
indistinguishable unless something asserts the difference** — here, the exit
code does.

**`scan` uses SCAN, never KEYS**, cursor to cursor, results deduplicated
(SCAN gives no uniqueness guarantee across iterations) and sorted. `KEYS`
blocks the server for the whole sweep and this Redis is shared with the
dashboards rendering from it.

**A pattern is not a key, and gets its own grammar.** `check_pattern` allows
`*` and `?` inside a segment and refuses everything else `check_key` refuses —
and adds one rule: **the namespace segment may not be globbed.** Relaxing
`check_key` instead would have legalised `*:*`: one argument that reads every
family on a Redis this repo shares with kvscf and the dashboards. A
publisher's read is a read of its own feed. Redis's `[abc]` classes and `\`
escapes are refused too — a character class is a footgun in a one-line shell
argument and buys a publisher nothing.

**What has not changed.** Still not a consumer API: anything that wants a
*feed* — sessions, a staleness verdict, anything rendered — uses `libkdash`.
Still the same key grammar through the same choke point. Still no model, no
freshness policy, no decoding: `get` returns bytes, `scan` returns names.

**Not done here, and deliberately:** removing the `kdash_auth` copies in
agent-skills and k-homelab. They are other repos' contracts, and k-homelab
WI 2546 already covers its half. That is the cleanup these verbs make
possible, not part of shipping them.

## CD-15 — HASH-shaped feeds parse from a field/value list, not a buffer

Every kpidash feed is a JSON document under one key, so `kdash_payload.c` was
entirely cJSON-over-a-buffer. `claude:session:*` and `claude:limits` are Redis
**HASHes** — the registry's first — and their schemas describe the *decoded*
record, with every value arriving off the wire as a string.

The parser signature follows the shape of the data rather than being forced
into the existing one:

```c
bool kdash_parse_claude_session(const char *host, const char *sid,
                                const char *const *fields,
                                const char *const *values, int nfields,
                                kdash_claude_session_t *out);
```

The I/O shell flattens an HGETALL reply into two borrowed pointer arrays and
hands them over; the pure core does the rest and stays testable with no Redis.
`claude:recent` really is JSON per list element, so it takes a buffer like
every other parser — one family, two shapes, and the shape is the schema's, not
a convention imposed on it.

**Every rule from [rules.md](../contracts/rules.md) survives the change of
shape**: a required field missing or malformed rejects the record whole, a
malformed optional is treated as absent, unknown fields are ignored, `*out` is
zeroed before the parse. What is genuinely new is that the "is this a number"
question cJSON answered for free must now be asked explicitly, and strictly — a
hash value of `"later"` must reject rather than read as zero.

Two consequences worth stating for the next HASH family:

- **The field cap is set above today's field count on purpose.** Both schemas
  are `additionalProperties: true`, and a cap sitting exactly on the known
  fields would start silently dropping *required* ones — and so rejecting valid
  records — the day a writer adds another. The reference implementation's cap
  of 16 sat exactly on `claude:limits`' 16 documented fields; this one is 32.
- **A partial hash can be a legitimate transient.** A `claude:session` carrying
  only `ts` is a keepalive that landed before the first full write, and
  rejecting it whole is correct — it is also the resurrection-race guard, since
  a statusline write after SessionEnd leaves exactly that shape.

## CD-16 — The claude derived model: derivation and ordering in, formatting out

kdeskdash's pure core does more than parse: it derives a 5-state display status
from published status × age, sorts sessions attention-first, and formats ages
and reset times. Sprint 006 split that at a deliberate line.

**In the library**, because they are the data model and two dashboards
answering them differently is drift:

- the 5-state derivation (`kdash_claude_display`) and the attention-first sort
  (`kdash_claude_sessions_refresh`);
- the **thresholds** — 15 min idle, 40 min stale, and the limits rule of "own
  stamp + writer cadence + grace, legacy fixed window when no cadence was
  published, scoped set never borrowing headline freshness". "When is a session
  probably killed" has one right answer for the fleet, not one per panel;
- lowercase enum words (`kdash_claude_disp_str`), which are the schema's own
  vocabulary — the same thing `kdash_service_state_str` returns.

**In the panel**, because CD-10 says the library has no rendering of any kind:
`cf_disp_label`'s uppercase strings ("BLOCKED ON YOU"), `cf_fmt_age` ("3m"),
`cf_fmt_reset` ("Tue 07:00"), and any placeholder for an absent `project`.

Two rules that make this reusable rather than one family's special case:

1. **The derivation composes on `kdash_ladder()` rather than beside it.** CD-6's
   3-state ladder owns the time bands; the published status only decides what a
   non-stale band renders as. The next HASH-shaped feed reuses the ladder
   instead of writing a sixth state machine.
2. **Thresholds are parameters, with the constants as defaults** — the shape
   `kdash_ladder(age_s, idle_s, stale_s)` already had. Policy that cannot be
   named at the call site is policy nobody can see.

One deliberate divergence from kdeskdash's `cf_display_status`, kept because it
is a behaviour and not an accident: **only `working` degrades to idle.**
`blocked` and `awaiting` both mean "your turn", and a turn does not stop being
yours because you took twenty minutes over it, so they stay prominent until the
ladder says stale. Age still has the last say at the stale boundary, because
the hooks cannot report a killed process.

## CD-17 — A dashboard control feed is ts-owned state, not a one-shot command

`kdash:panel:<host>` (sprint 007) is the first feed that tells a dashboard to
*do* something rather than describing the world to it. rules.md already offers
a **one-shot command** pattern — a STRING consumed with `GETDEL`, where
consumed means handled — and it looks like the obvious fit. It is the wrong
one, for two reasons that point the same way.

**`GETDEL` is a write.** libkdash exposes no write path at all (CD-5), and a
handle that could delete a key is a handle that could delete the wrong one.
Taking the one-shot pattern would mean carving an exception into CD-5 for a
cosmetic feature — spending the property that makes the library safe to link
into three dashboards, to save a consumer from keeping one `double`.

**A command must be edge-triggered, or it fights the human at the keyboard.**
This is the part that is easy to miss. A level-triggered reading of the same
key — "Redis says `desktop`, so be showing the desktop" — means that the moment
Ken switches a VT by hand, the panel yanks it straight back, and keeps doing so
forever. So the consumer acts on `ts` **advancing** and on nothing else:

- a republish with an unchanged `ts` is the same command, and does nothing;
- a stamp older than the reader's window is not replayed at all, so a panel
  that was off for an hour comes back to its own screen;
- clock skew reads as fresh, per rules.md.

kstudiodash's `--claim-after` already applies exactly this one-shot discipline
to the boot race, for exactly this reason; this inherits it rather than
inventing a second rule.

**Where the rule lives.** In the library, as `kdash_panel_actionable()`, not in
each panel — same reasoning as CD-16. "Is this a command I have already acted
on" has one right answer, and a second dashboard deriving it independently is
how two panels come to disagree about what a button press means. Thresholds are
parameters with `KDASH_PANEL_WINDOW_S` as the default, as everywhere else here.

**What this decision costs.** A command whose consumer was down for longer than
the window is silently dropped, and nothing tells the publisher that. That is
the right trade for a screen switch — pressing the button again is free, and
acting on a stale one is worse than not acting — but it would be the wrong
trade for a command with a side effect the user cannot see, and a future
control feed that needs delivery guarantees needs a different pattern, not a
wider window.

## CD-18 — A condition flag is presence-owned: no TTL, no window, and nothing the reader cannot parse — payload or key — ever clears it

`kdash:stale:<host>:<deployer>` (sprint 008) records that a deployer wanted to
push to an intermittently reachable host and could not. rules.md offers two
freshness rules and this feed can use neither, so it establishes a third.

**Not expiring (TTL).** A TTL is a self-clearing flag, and the only thing
allowed to clear this one is a verified sync. The TTL guidance is "≈ 3× write
cadence", and there is no cadence to multiply: a skip is an *event*, not a
heartbeat. A deployer that skips komarchy once and is then never run again must
leave the flag standing — that is the true state of the world, and it is
precisely the state an operator needs to see.

**Not ts-owned either.** The same argument one level up, and the more dangerous
of the two because the shape is otherwise identical to `services`. Those age
out because a silent writer means "nobody knows". Here a silent writer means
the host is *still* unreached, so a reader applying a staleness window would
make the longest outages produce the greenest dashboards — the exact inversion
of what the feed is for.

**So presence is the truth.** `SET` on a skip, `DEL` on a verified sync,
absence is the only all-clear. The payload's `stale` field is pinned
`const: true` in the schema rather than merely documented, because a writer
reaching for `stale: false` to clear the flag would leave the key — and
therefore the flag — up. There is no false; clearing is a `DEL`.

**And nothing the reader fails to understand may clear it — payload or key.**
This is the part that has to be
written down, because it contradicts a rule that is otherwise absolute here: a
reader validates at the choke point and skips a record it cannot parse
(rules.md, CD-6). Skipping *this* record renders as all-clear — a parse bug in
the reader would silently report a three-week-old outage as healthy. So the key
carries the signal and the payload only enriches it: a reader that cannot parse
the payload still reports the host stale and drops the detail. Any future feed
whose *presence* means "something is wrong" inherits this inversion; feeds that
describe the world keep the ordinary skip-the-record rule.

**The same argument reaches the key, and it had to be said out loud** (sprint
009, WI 1935; raised by kpidash sprint 017 and upheld as an extension rather
than a reading). An off-contract *key* is more dangerous than an off-contract
payload, not less: a dropped payload still raises its host, while a dropped key
renders nothing at all — the false all-clear in its most complete form. And
these keys are reachable in production, because the publisher wrappers validate
the namespace and the token charset but **not this family's segment count**
(established in sprint 008 and carried as an explicit warning to both writer
slices). `kdash:stale:komarchy` and `kdash:stale:a:b:c` are both things a
writer can produce today.

So the rule generalises to: **the inversion covers anything the reader cannot
fully understand about a record whose presence is the signal — payload and key
alike — and it stops only where the record cannot be attributed to a subject at
all.** Concretely, and as kpidash implemented it:

| key | reader does |
|---|---|
| `kdash:stale:<host>:<deployer>` | raises `<host>`, names `<deployer>` |
| `kdash:stale:<host>` or `kdash:stale:<host>:a:b` | **raises `<host>`**, deployer renders `(unknown)` |
| `kdash:stale:` (no host at all) | **ignored** |

The last row is the honest boundary rather than an inconsistency. The inversion
exists to protect a signal that can be *attributed*; a key naming no host is not
a signal about any host, and there is nothing to put on a card. Raising an
unattributable flag would trade a false all-clear for a false alarm nobody can
act on.

Feeds that describe the world still keep the ordinary skip-the-record rule —
this is not a licence to render junk generally. It applies to the presence-owned
family only.

**What this decision costs.** Nothing garbage-collects. A flag for a host that
was decommissioned, or a deployer that was retired, sits in Redis forever and
no timer will ever remove it — the same property that makes the feed honest
about a long outage makes it unable to notice it has become irrelevant. That is
the right trade for an operator-facing "something is behind" signal, where a
false all-clear is much worse than a stale entry a human can see and delete.
It would be the wrong trade for anything high-cardinality or machine-consumed
without review, which would need a reaper rather than a longer window. The
mitigation here is that the key names both parties, so whoever retires a host
or a deployer can see exactly which keys to delete.

**Second family, sprint 020: `kdash:update:{host}:{kind}`** (WI 3641). An
update run that needs Ken is a condition flag in exactly this sense, so it takes
this decision whole: presence is the flag, DEL the only all-clear, an
unparseable payload still raises the host, and `since` is carried, never
restamped. One choice was new. The WI offered one key per host or one per
(host, kind), and this takes **per kind**. Two issues can stand at once (a held
package and a pending reboot), each clears on its own evidence, and a single
key would make every writer read-modify-write the other issue's state to clear
its own. The kind vocabulary is open, and a reader renders an unknown kind by
its `issue` line rather than dropping it — dropping a presence-owned flag is
the false all-clear this decision exists to prevent. The retirement cost
above came due in the same sprint: kstudio left the homelab, and only a person
enumerating `kdash:stale:kstudio:*` with SCAN could have removed what it left
(WI 3986 found nothing left by then).

## CD-19 — The per-host secrets file comes first, and the mode policy travels with the candidate

Program korg:2440 gives the homelab one copy of each infrastructure password
per host, rendered by k-homelab from the age store, and says every tool we own
reads it there. For the publishers that is not a new mechanism — CD-12 already
walks env files — so this is an ordering change plus the two rules the new file
forces.

**The order**, and only the first rung is unchanged from CD-12:

| # | rung | notes |
|---|---|---|
| 1 | `$REDISCLI_AUTH` | the explicit override; no file is consulted |
| 2 | `$KDASH_AUTH_FILE` | **exclusive** — set it and no other candidate is tried |
| 3 | `%ProgramData%\khomelab\secrets.env` | only when `ProgramData` is set |
| 4 | `/etc/khomelab/secrets.env` | the per-host file on Linux and macOS |
| 5 | `$XDG_CONFIG_HOME`/`~/.config`/`kdash/redis-auth.env` | **deprecated** |
| 6 | `…/kpidash-client/redis-auth.env` | **deprecated** |

`ProgramData` is read from the environment **at run time and never defaulted**.
`C:\ProgramData` is what it resolves to on Ken's machines today and that is not
fixed — VMs elsewhere routinely resolve it to another drive (Ken, 2026-09-12) —
so an unset variable **skips** rung 3 rather than guessing it. The rung is
driven by the environment rather than by a compile-time platform check, which
is also what lets `just check` prove nothing is hardcoded: there is no Windows
CI, and pointing `ProgramData` at a temp directory is a unit test on kai.

### The mode policy is a property of the source, not a single threshold

The per-host file is `root:khomelab 0640`. CD-12's rule refused **any** group
or other bit, so the naive change — add the path, touch nothing else — does not
prefer the new file. It makes every publisher on every converged host
hard-error, because the walk returns the first existing candidate's error
rather than falling through.

So each candidate carries the ownership model it expects:

| model | files | refuses |
|---|---|---|
| private | the per-user files (rungs 5–6) | any group or other bit (`mode & 0o077`) |
| shared | the per-host file, and `$KDASH_AUTH_FILE` | group **write**, any other bit (`mode & 0o027`) |

Group **read** is the per-host file's access mechanism — refusing it would
refuse the contract k-homelab publishes. What stays refused everywhere is group
write (any `khomelab` member could change the password every host reads) and
any world bit (which defeats the group entirely). `0640` passes; `0644` and
`0660` do not. `$KDASH_AUTH_FILE` takes the shared policy because a caller
naming a file explicitly must be able to name *that* file.

**A file too open still stops the walk, on every rung including the shared
one.** That is the property CD-12 called load-bearing, and a mis-rendered
world-readable fleet password being silently *used* is worse than publishers
failing loudly.

### Two outcomes on the per-host rung mean "keep looking", not "stop"

| outcome | per-host file | per-user file |
|---|---|---|
| exists, cannot be read (`EACCES`) | skip, keep looking | fatal |
| exists, readable, no `REDISCLI_AUTH=` line | skip, keep looking | fatal |
| exists, mode cannot be trusted | fatal | fatal |

The per-host file is **shared, multi-key and not ours**: nine keys across eight
hosts, rendered by another repo, with each host's manifest granting a subset.
"I am not in `khomelab` yet" and "my key is not on this host" are states of the
fleet, not faults in the file. Measured 2026-09-12: `ken` is in `khomelab` on
kubs0 and is **not** on kai, so the fatal reading would have stopped kai's
publishers the moment this shipped and kept them stopped until the changeover
(korg:2436) declares `ken` in kai's `secrets_group_members`.

On the per-user files both stay fatal. Those files exist for exactly one reason,
and silence there is the fault CD-12's refusal was written to make noisy.

### Where the password came from is reported by the executable, not the library

Neither wrapper's library has ever written to stderr, and CD-10 is why. So
`resolve()` returns the answering source and path alongside the password, and
the reporting belongs to the thing with a user: `kdash-pub` names the route
under `endpoint`/`--verbose` and warns unconditionally when a deprecated file
answered; the Python side exposes `publisher.auth` and `selftest.py` prints it.
It also turns "the per-host file wins, and a per-user file is deprecated" into a
gate assertion rather than a stderr scrape.

**What this decision costs.** Between this sprint and korg:2436 the fleet
answers from *both* kinds of file depending on the host, and the deprecation
warning is the only thing that says which. That is deliberate: the alternative
orderings either break hosts that have not been granted access yet, or require
this repo to grant group membership, which is k-homelab's manifest and not
kdashdata's to write.

## CD-20 — Two families join on a shared key, and the shared identity is verified before it is relied on

`kdash:agentact:{host}:{sid}` (sprint 012) carries a process monitor's verdict
on a Claude Code session. `claude:session:{host}:{sid}` carries that session's
own published status. A panel wants both on one row, and the cheapest way to
get them there is for the second key to be derivable from the first — which is
what happens when the two families use the same tokens in the same positions.
A reader holding one row has the other's key already: no lookup, no mapping
table, no third key to keep in step, no join at all in the sense that would
need code.

It is the first time a `kdash:*` family has deliberately mirrored a
grandfathered family's key, and the rule that makes it safe is the one that
was easy to skip: **the shared identity has to be an identity, and you have to
go and check.**

Here it is genuinely one thing wearing two hats. The Claude Code hooks key
`claude:session` on the hook payload's `session_id`. klaude-top never sees a
hook — it locates the session's transcript file from `/proc` — and that file
is named `<session_id>.jsonl`, so the uuid it takes off the filename *is* the
hooks' `{sid}`. That was confirmed live on kai against a running session
(`$CLAUDE_CODE_SESSION_ID` equal to the transcript's basename, and
`claude-pub.sh` keying on the hook's `session_id`) rather than inferred from
two things looking uuid-shaped.

**The failure this avoids is silent and total.** Two families keyed on tokens
that merely *resemble* each other produce a join that returns nothing —
correctly, at every level: both publishers work, both readers parse, every key
is well-formed, and the panel simply never shows the two halves together. There
is no error to notice and no malformed record to skip. Every other contract
fault in this repo announces itself somewhere; this one would have looked like
a feature nobody got round to finishing.

**What the shared key does not create is a dependency.** Either family may be
absent and each is independently publishable. So a missing `agentact` row means
*unknown* — nobody is monitoring that host — and never *idle*. That distinction
matters concretely: klaude-top is Linux-and-`/proc` only, so cleo will never
write this feed, and a panel rendering absence as "no agents here" would be
asserting something no writer ever said. Key absence on the other expiring
feeds means the source is offline; on this one it means nobody is looking.

The general rule for the next family tempted by this: **borrowing another
family's key tokens is a contract with that family**, so name the borrowing in
both registry entries, verify the identity against running data, and say what
absence means on each side — because the shapes will keep matching long after
the meanings stop.

## CD-21 — A new family may sit outside `kdash:`, and mirroring a sibling's field set beats describing itself accurately

`ghcp:session:{host}:{sid}` (sprint 012) is the Copilot CLI's session feed. It
breaks two of this repo's defaults at once, and both breaks buy the same thing.

**It is outside the `kdash:` namespace.** rules.md reserves
`kdash:<family>:<…>` for new shared feeds, and this is a new shared feed. But
kxeneon's Agents panel already read `ghcp:session:*`, and the sprint-004 ruling
already spelled it that way, so the name existed in a consumer and in a
decision before it existed in Redis. Renaming a family that has no writer yet,
to satisfy a rule whose entire purpose is that names stay put, would spend
exactly what the rule protects. The exception is recorded in rules.md as a
decision with a reason rather than left to be inferred from the registry, and
it carries its own consequence: being *new* rather than grandfathered, `ghcp:*`
has nothing to migrate opportunistically and is frozen from day one, so a
change to it is a versioning event and not a migration. The next family
tempted outside `kdash:` needs its own argument; this one is not a precedent.

**Its field set is `claude:session`'s, not Copilot's.** Same names, same
meanings, same required `status`/`ts` pair, same resurrection-race guard —
including an enum wider than Copilot can fill. Copilot is not Claude, and a
field set designed for it alone would describe it more accurately. It would
also double every consumer's parsing and display code for the privilege:
kxeneon's `parse_session`, libkdash's derivation and CD-16's attention ladder
all apply to both families unchanged only because the records are the same
record. A session row renders identically whichever agent produced it, and
anything Copilot has that Claude does not can arrive later as an added field,
which the additive rule already allows. **Consumer reuse beat descriptive
accuracy, deliberately** — that is the decision, and it is the one to revisit
if the two agents ever diverge in what they can report rather than in what they
are called.

**The measured half, and why it is in the contract rather than in the
publisher.** The hook set was probed live on kai against Copilot CLI 1.0.83: a
temporary hook file declaring every candidate event, two real sessions, each
event's stdin captured. Three findings shape what this feed can mean, and none
was guessable from the field names.

There is **no turn-end event** — the complete set is `sessionStart`,
`sessionEnd`, `userPromptSubmitted`, `preToolUse`, `postToolUse`,
`errorOccurred`, and nothing fires when the agent finishes replying. So a
publisher can raise `working` and can DEL on `sessionEnd`, and can never
observe `awaiting`. A Copilot session genuinely waiting on its user keeps
saying `working` until the reader's freshness ladder ages it. That blind spot
is the feed's, not a publisher bug, which is why it is stated in the schema
where a reader meets it rather than in the code that could not have avoided it.

`timestamp` arrives in **milliseconds**, and `ts` is unix seconds everywhere
here. A pass-through would put every record a thousand-fold into the future,
and since readers treat negative ages as clock skew and therefore fresh, a
session that ended weeks ago would read as live forever — with every publisher
succeeding, every reader parsing, and nothing anywhere reporting an error. The
same shape as CD-20's silent join failure, from the opposite direction: a unit
mismatch does not fail, it lies.

And `userPromptSubmitted` fires **before** `sessionStart`, reproducibly, in
`-p` mode. A publisher treating `sessionStart` as the first write clobbers a
record that already exists; taking `started_ts` from the payload's own stamp is
correct in either order. The general form, and the reason all three are written
down: **a hook contract's guarantees are its event ordering and its units, and
neither is visible in a field list.** Probing costs one session; assuming costs
a feed that looks healthy and is wrong.

**The postscript, and the one part of this decision that is now machine-checked
(sprint 013).** Everything above landed in sprint 012 — schema, registry
section, rules.md exception, this decision — and neither publisher wrapper was
taught the namespace. `kdash-pub` refused every `ghcp:*` write as off-contract
for as long as the contract said it was legal, and it was found by a consumer
repo's live acceptance rather than by anything here.

Both per-language gates were green throughout, and correctly so: each tests its
own side against itself. Nothing compared the contract to the enforcement,
because declaring a family is an edit to `contracts/` and accepting one is an
edit to `publishers/`, and no gate read both. **A decision recorded in three
documents and no code is a decision the code can contradict silently** — which
is the same failure shape as CD-20's silent join and this decision's own
millisecond `ts`: nothing errors, the wrong thing just happens.

`scripts/check.py` now holds `contracts/registry.md`'s families against both
`NAMESPACES` allowlists in both directions — a documented family no publisher
accepts, and an accepted namespace the registry does not document, are each a
failing gate. It lives in `check-docs` because that is the only gate positioned
to read both sides; it reads them as text, so it stays free of the network and
git-credential cost CD-11 keeps out of that gate. The general rule, for the
next family: **adding one is two edits, and `just check` now insists on both.**

## CD-22 — One control family per verb, and the dashboard owns its own screen vocabulary

Sprint 014 gave kdeskdash the command channel kstudiodash has had since sprint
007, because a panel that keeps its durable state in a file (program
korg:2935) still has to be reachable. Three commands were wanted — switch
mode, take a screenshot, inject one-shot GoL/GoLZ settings — and the proposal
left open whether to widen `kdash:panel:<host>` or add siblings. Siblings, for
three reasons that each decide it independently.

**One `ts` is one command's identity.** CD-17 made the stamp *the command*,
not the record's age. A payload carrying two commands carries two identities
under one stamp, so acting on either means re-acting on the other; per-field
acted stamps would be sibling keys smuggled inside one payload. Each verb gets
its own key, its own edge and its own `acted_ts`.

**Widening `want` is a breaking change the rules forbid in place.** `want` is
a closed enum — `dash` | `desktop` — with a live reader (kstudiodash
`src/feeds.c`, `src/run.c`). Opening it to a desk panel's screen names would
retype and re-mean a required field, which
[rules.md](../contracts/rules.md) answers with a new family segment
(`kdash:panel:v2:…`), never a mutation in place. That would move the one
consumer this family has, to serve a second one that does not need it.

**And they are two axes, not one.** `want` is the coarse question every
dashboard *host* has: is the dashboard on the screen, or has it yielded the
display? `mode` is which screen *within* the dashboard. kstudio answers only
the first, a desk panel only the second, and a dashboard that one day answers
both reads two keys that compose rather than one that has to mean both.

So the family grew two siblings — each 3 segments, each ts-owned, each acting
on CD-17's rule verbatim and with its own `acted_ts`:

| key | verb |
|---|---|
| `kdash:panel:<host>` | show the dashboard, or yield the display (**unchanged**) |
| `kdash:panelmode:<host>` | show this screen, optionally configured like this |
| `kdash:panelshot:<host>` | capture the screen |

**Vocabulary belongs to the dashboard; shape belongs to the contract.** This
is the part that generalises. `mode` is not a closed enum and `settings` is
not a field list, because enumerating three dashboards' screens and every
mode's tuning knobs here would mean editing a fleet contract every time a
panel gained a view or a slider. The schema validates the **shape** — a
lowercase token for `mode`, an object of short text values for `settings` —
and the dashboard validates the **meaning**: a mode it does not have is a
command it ignores, a setting name it does not know is ignored per the
additive rule, and every name *absent* keeps the value the mode would have
used anyway. That last clause is not new behaviour; it is exactly what
`HGETALL` plus apply-the-present-fields did on the two `kdeskdash:*:settings`
hashes, carried onto the wire so it survives the local Redis being retired.

Values are text rather than JSON numbers for the same reason: a HASH's values
were text, the mode already parses text, and a number on the wire would need a
formatting rule for two consumers to disagree about.

**Settings ride the mode command rather than getting a third family.** They
are always *a mode's* settings, and "show golz, seeded like this" is one
command that the old two-key dance — plant the hash, then switch the mode —
could only approximate. Naming the mode already showing is legal, and is how
settings are injected without a switch. The cost, stated because it is a real
capability lost: a hash could be planted *in advance* and picked up whenever
that mode next started, and a 60 s edge window cannot express that. Planting
in advance is what the mode command now is.

**What was rejected**, so it is not re-proposed: a `kdash:panelstate:<host>`
feed published by the panel so central could see which mode it is in. Nothing
reads it — the reader imagined for it was a human at a `redis-cli` — and it
would put a write path on a consumer for visibility alone, which is CD-5's
property spent on nothing. It stays additive if a second reader ever appears;
a new family costs no migration.

## CD-23 — The central Redis password is a control-plane credential, and the answer is OQ-2

Worth saying out loud at the point it became true rather than the point it
bites. `kdash:panel:*` already meant that anyone holding `REDISCLI_AUTH` could
switch kstudio's screen. Sprint 014 adds capture-the-screen with a
caller-supplied path, and CD-8's amendment puts cleo's focus channel — token
and all — on the same instance. The fleet password now commands panels and, by
way of that token, opens windows on a workstation.

This is **accepted, not mitigated per feed**, and the reasoning is that a
per-feed guard cannot work: every one of these keys has to be writable by
something, the writers are ordinary fleet hosts running `kdash-pub`, and a
guard the publisher wrapper enforces is a guard `redis-cli` walks straight
past. The real split is **OQ-2** — a Redis ACL with a write-capable publisher
identity and a read-only consumer identity — which is where this belongs, and
is why that question is still open rather than a nice-to-have.

Two things do belong here, and both are on the consumer's side of the wire:

- **A path from the wire is not a path to trust.** `kdash:panelshot:<host>`'s
  `path` is absolute by contract, so it can never resolve against whatever the
  dashboard's working directory happens to be, and the dashboard should refuse
  one outside a directory it owns. The contract cannot enforce that — only the
  panel knows which directories those are.
- **None of this is a write path for the library.** libkdash reads these keys
  and CD-5 is untouched: a panel acting on a command does its work locally and
  never writes an ack.

## CD-24 — A schema carries the records that prove it: `examples` pass, `x-counterexamples` must fail

Until sprint 015 a schema in this repo was documentation that happened to be
machine-readable. `just check` proved it **parsed** and was **registered**;
`tests/test_payload.c` tested the C parsers, which exist only for feeds that
have a C reader. Nothing anywhere held a payload to a schema, and the wrappers
validate namespace and key grammar, not shape. A feed's schema and a feed's
data had never met (WI 1926).

The cost was not hypothetical. `kdash:stale:{host}:{deployer}` types `since`
as a **number**; both of its writers live in repos whose other timestamp is an
ISO 8601 string, and k-homelab's `.state/last-seen` is literally
`2026-09-05T04:10:40Z`. A writer reaching for the format already in its hand
would have published a string, passed every wrapper, landed in Redis looking
fine, and surfaced as a blank card in kpidash two slices downstream — with the
cause as far from the symptom as this repo can arrange.

**The decision: option 2, and not the dependency.** Taking `jsonschema` would
have caught everything and been three lines of work. It was declined because
`check-docs` and `check-python` are stdlib-only *on purpose* — "this runs with
nothing installed" is a property of this repo's gates, and spending it to make
a gate is the thing the conventions specifically forbid ("add no dependency to
make a gate"). The alternative is a small engine for the constructs actually in
use, which is `scripts/jsonschema_mini.py`: about 250 lines, sixteen assertion
keywords, no imports beyond `re`.

**Where the records live: in the schema file.** Two arrays at the root.

- `examples` — standard JSON Schema annotation, so a real validator reads them
  too. Every entry MUST validate.
- `x-counterexamples` — this repo's own, ignored by every real validator:
  `{"record": …, "why": "…"}`. Every entry MUST be **rejected**, and the `why`
  is required, because a negative case whose point nobody wrote down gets
  deleted by the next person who cannot see it.

Next to the schema rather than in a test file, because the two drift apart the
moment they are in different directories — and because the counterexamples are
the best documentation the schema has. `kdash-stale.schema.json` now carries
the ISO-string record as a named counterexample; a writer reading the contract
meets the trap before making it.

**Records are DECODED records.** HASH-shaped feeds (`claude:*`, `ghcp:*`)
arrive off the wire as strings for every field and the schemas describe them
decoded (CD-15). Several counterexamples are exactly the undecoded wire form,
which makes the rule concrete instead of a sentence in rules.md.

**The engine refuses what it does not implement, and that is the safety
property.** A keyword outside its sixteen — `anyOf`, `$ref`, `format` — raises
rather than being skipped, and the walk that checks this is deliberately
separate from validation: `validate` descends only into fields an example
actually carries, so a rarely-filled property could otherwise grow an
unimplemented keyword and go unchecked until somebody wrote an example for it.
A validator that ignores what it does not understand reports success it has not
earned. This repo has already met that failure once in prose — sprint 012
legalised `ghcp:*` and both per-language gates stayed green while every write
was refused (WI 2781) — and the answer there was the same one: make the check
compare two things, and make an empty result a failure rather than a pass.

Two semantics are written down because they are where a hand-rolled validator
goes quietly wrong, and both have counterexamples in the corpus:

- **`true` is not `1`.** Python's `True == 1`, so `{"const": true}` would
  accept `1` and `{"enum": [0, 1]}` would accept `false`. Both shapes are live
  here (`kdash:stale`'s `stale`, `claude:limits`' `scoped_active`).
- **`$` means end of input.** JSON Schema patterns are ECMA-262 without `m`;
  Python's `$` also matches before a trailing newline, so `"kai\n"` satisfies
  `^[A-Za-z0-9._-]{1,63}$` under `re` and violates the host-token contract. A
  trailing newline is the classic shell-capture slip, so the gap is closed
  rather than tolerated.

**What this is not.** It is not runtime validation: the wrappers still do not
validate payloads against schemas, and nothing on a hook path grows a JSON
Schema engine. It is a gate on the contracts, which is where a wrong shape is
cheapest to catch. Whether a publisher should validate before writing is a
separate question with a latency budget attached, and nothing here answers it.

## CD-25 — `endpoint` answers *where*, `check` answers *whether* — and they stay two verbs

`kdash-pub endpoint` resolves the endpoint, opens a socket, and stops. It
issues **no command**. Redis checks AUTH when AUTH is *sent*, so a wrong
password is caught right there — but sending **none** to a server that
requires one opens the socket happily and fails `NOAUTH` only on the first
real command.

Measured on kubs0 2026-09-12 and again on kai 2026-09-21 (WI 2492), against
the authenticated `rpi53:6379`:

| invocation | `endpoint` | `check` |
|---|---|---|
| password from the per-host file | 0 | 0 |
| `REDISCLI_AUTH=<wrong>` | 2 | 2 |
| `--no-auth` — no credential sent at all | **0** | **2** (`NOAUTH`) |

That third row is the problem, and it matters because `endpoint` is what this
repo points at for live verification: `CLAUDE.md` said the socket paths "are
verified live with `just dump` and `just pub-endpoint`", and program korg:2440
asks each consumer to prove it authenticates from the new file. A probe that
returns 0 without a credential is the "an empty result and a suppressed
failure are indistinguishable" trap — it needs a paired negative control to
mean anything, and every caller had to know that.

**The decision is to add a verb, not to change one.** Making `endpoint`
round-trip a command would change what exit 0 means for every existing caller
and turn a resolve-and-connect probe into a reachability-and-auth probe — a
behaviour change to a published CLI, which is a contract call. Adding `check`
is not, and it leaves the cheap question askable:

- **`endpoint`** — where would this host write? One resolve, one connect,
  `host:port` on stdout. Unchanged since sprint 003, and still the right call
  when that is the question. Its limit is now stated in `--help`, in the
  binary's own module docs, and in `publishers/README.md`, because a sharp
  edge documented only in a decision record is documented nowhere a caller
  stands.
- **`check`** — would a write be accepted? Everything `endpoint` does, plus a
  `PING`. Exit **0** accepted, **1** khlenv holds an explicit null for this
  stem (deliberately nowhere — an answer, not a fault), **2** could not ask.
  `--best-effort` leaves all three alone, exactly as it does for `get` and
  `scan` and for the same reason: on a verb whose exit status *is* the answer,
  folding "I could not ask" into 0 is how a probe starts lying.

What `check` proves is stated narrowly on purpose: the endpoint resolved, the
socket opened, and the server **accepted an authenticated command**. It does
not prove this connection may *write* — that would need a write, and a probe
that writes is not a probe. `PING` because it is the cheapest command that
goes through the auth gate and changes nothing.

**The Python wrapper needs no equivalent, for a different reason than it
looks.** `Publisher.connect()` has the same property and worse — redis-py's
client is lazy, so it opens no socket at all and asserts nothing — but it was
never sold as a probe. Every path that reaches Redis (`get`, `scan`,
`publish_latest`, `publish_expiring`, `publish_event`) issues a real command
and so authenticates for real. There is no false claim to fix; adding a probe
would be inventing one. The docstring now says `connect()` opens no socket,
which is the part that was overstated.

## CD-26 — korg data reaches a dashboard as a `kdash:korg:*` feed on central, written by a publisher that reads korg's rollups (sprint 018)

korg WI 1803, filed by the overseer of program korg:1785 after kstudiodash 005.
kstudiodash's board keeps its lower-left blank for kfdc's **Rate of Fire**, and
**Awaiting Ken** wants the same source. Both are **korg data**. korg is
HTTP+JSON on kubsdb, and until now nothing in this registry carried any of it.
kstudiodash's rule since its hold comment (korg:1728) is *everything through
libkdash*, so the widget could not honestly be scheduled until this repo, as
contract owner, said how the data gets there. The decision is recorded here so
that whoever builds the widget does not settle it by default.

**The decision: option 1.** A publisher reads korg's own rollups over korg's
public REST interface and writes a `kdash:korg:*` family to the **central**
Redis. Dashboards read it through typed libkdash readers, like every other
feed. This is CD-1 applied without exception: shared, cross-dashboard data
lives on central, publishers push, and dashboards pull. The feed is shared from
day one. kstudiodash wants it, and korg-dash is named in its own
backlog as the glanceable korg summary feed for kdeskdash (korg-dash WI 618).
One feed gives both panels one answer.

**Option 3, a dashboard calling korg's HTTP API directly, is rejected, and
the rejection is on the record rather than left to drift.** It is the fastest
path, and it would be the first crack in the one-way-through-the-library rule
that the whole program was built to defend. Four reasons, each enough on its
own:

- **Every panel becomes an HTTP client of the system of record.** Each one
  polls korg on its own cadence, grows its own JSON parsing of korg's shapes,
  and breaks separately when korg's API evolves. This contract exists so that
  a producer's shape change is absorbed in one place.
- **It bypasses CD-6.** A dashboard's degrade-don't-block behaviour is built
  around one dependency, the central Redis, with freshness from `ts`. A second
  live dependency with its own failure modes (TLS, DNS, a korg restart, a
  kubsdb reboot) is a second degradation story in every panel.
- **Two dashboards would compute two answers.** kfdc's Rate of Fire totals
  line exists to enforce *no two figures may imply a comparison they do not
  support* (kfdc sprint 011). A panel that derives its own figures from raw
  rows is where that rule quietly stops holding.
- **It is invisible to this repo.** A feed nobody registered is a feed nobody
  can find, which is the failure `check-docs` was built to stop.

**Option 2, an HTTP client inside libkdash, loses for the reasons CD-9
already gave.** The library has two dependencies and refused a third
(libcurl). It speaks khlenv's HTTP by hand only because that is one
unencrypted GET. korg's API is not that small, it is TLS on the tailnet, and
its shapes are korg's to evolve. Option 2 would put korg's release cadence
inside a C library linked by three dashboards on two architectures, where every
korg shape change becomes a libkdash release and a rebuild of every panel.
Option 1 absorbs the same change in one publisher, with no C in the loop. It
would also still leave every panel an HTTP client of korg, with the fan-out
cost of option 3, only better hidden.

### The feed (provisional; the schema lands with its first writer)

Two keys, one per korg read, so a key's `ts` always names **one consistent
snapshot**:

| Key | Source read | Pattern | What it carries |
|---|---|---|---|
| `kdash:korg:board` | `GET /api/board` (`get_board`) | latest-value, ts-owned | kfdc's panels, in kfdc's words: `fire_missions` (active proposals: title, project, covered counts), `on_deck` (queue depth), `commanders_call` (the awaiting lane: title, kind, age), `operations` (live programs: title, status, slice counts). Each list is capped, and **each cap names its overflow count**. kfdc's "nothing disappears silently" applies to a feed too. |
| `kdash:korg:rate_of_fire` | `GET /api/work-items/flow?days=N` (`work_item_flow`) | latest-value, ts-owned | korg's flow series **as korg computes it**: `{day, added, closed, backlog, added_durable, closed_durable}` per day, plus `backlog_before`, `durable_after_days`, `timezone`. |

The vocabulary is **kfdc's, not the dashboard's**, because kfdc owns the
board language (Fire Missions, On Deck, Commander's Call, Operations, Rate of
Fire) and a second dialect is how the two surfaces would drift apart.
kstudiodash's **Awaiting Ken** widget is a rendering of `commanders_call`. The
widget keeps its own title, and the feed keeps kfdc's name.

**The publisher summarises and never re-derives.** The durable split,
`backlog`, and which rows are "awaiting" are korg's computations. The
publisher copies them. It never recomputes them from raw work items, so the
feed can never disagree with kfdc. The dashboard owns only presentation
(CD-10's line, unchanged).

**Both keys are ts-owned, not expiring.** A stale board is still the last
true board. The reader owns the window, and a panel shows age rather than
blanking (CD-6).

### Stated defaults — decided when the publisher is built, not here

- **Cadence:** `board` every **60 s**, and `rate_of_fire` every **5 min**.
  The flow series is day-granular, and only today's row moves within a day.
  Suggested reader windows are 180 s and 15 min.
- **Where it runs:** a systemd user timer on **kubs0**. kubs0 is always on and
  already a `kdash-pub` host (CD-13) with the CD-12 env file. Running on
  kubsdb, next to korg, would make kubsdb a fifth publisher host for no gain,
  because the read is one HTTPS call either way.
- **Which repo owns it:** **korg-dash**, whose stated purpose is the glanceable
  korg summary feed (WI 618). It is a korg *reader* through korg's public
  interface. korg itself gains no Redis dependency and the system of record
  stays unaware of dashboards. It writes through `kdash-pub`, and `kdash` is
  already in both wrappers' allowlists, so no publisher change is needed.
- **Finding korg:** CD-4 governs Redis endpoints only. The publisher finds
  korg the way korg's other clients do, and that is not this contract's
  concern.

Any of the three defaults may change when the work is planned. What may not
change without amending this CD is the direction: publisher → central →
libkdash → panel, with no panel speaking to korg.

**Nothing is built by this decision.** No schema, no reader, no writer. The
registry row is marked provisional, and the schema lands with the first
writer, validated by its own examples (CD-24). The kstudiodash consumer work
and the publisher get planned when someone picks them up.

## CD-27 — A feed with a fixed consumer is versioned by its key, carries only what that consumer draws, and makes its producers state what they cannot measure (sprint 019)

korg WI 4060, slice 2 of program korg:4068 (the network-health card on
rpi53's kpidash). The consumer came first. Ken picked design "B · Rail" in
slice 1 (korg:4059), and its field list was the brief. The contract is
`kdash:net:{host}`
([schema](../contracts/schemas/kdash-net.schema.json),
[registry](../contracts/registry.md)).

**Namespace.** The WI sketched `kpidash:net:<host>` and left the key to this
repo. `kpidash:*` is grandfathered and frozen (CD-3), so a new feed goes in
`kdash:` (rules.md). The new key costs nobody anything, because neither
end has been written yet.

**Version.** This is v1, and the field names are pinned. korg:3955 set the
rule for the gratch panel: a producer change must not be able to blank a
card silently. rules.md already has the mechanism. A breaking change is a
new segment, `kdash:net:v2:{host}`, and a v1 reader's exact-segment parse
skips it. So the version is in the key. It is not a payload field a reader
would have to check, and it is not a schema `$id` nobody reads at run time.

Five rulings the brief left open. Each took the brief's default unless noted.

1. **`drops` comes from the producer.** It is an event list of unix seconds,
   one per link-down in the last hour, oldest first, capped at 64. The
   alternative was for the panel to diff `lfc` between polls. That fails
   twice: the panel restarts and loses its history, and two polls can say a
   drop happened but not when, while the card puts a tick on the sparkline
   at the moment of each drop.
2. **There is no uplink-load field.** Attributing a host's bytes to "left
   the fabric" needs flow accounting no producer has. The card's UPLINK tile
   shows the 1G link up or down, which the panel derives from `reach`.
3. **Freshness is the host-card convention.** The key is written about every
   5 s with `EX 15`. Absence means the publisher is gone, and `ts` dates the
   last value the reader kept. kpidash's stale rendering therefore applies
   unchanged (WI 4062, and kpidash WI 2944's convention). Inventing a
   ts-owned variant would have meant a second staleness rule on one panel.
4. **cleo, with a single NIC and no bond, fills the same shape.** It sends
   `bond: false` and `leg: "5g"`. **`lfc` and `lfc_delta_24h` are required
   and `null`, never absent.** The brief offered either. Absence is
   indistinguishable from a producer that dropped the field, while
   present-and-null is a statement ("there is no such counter here"), and
   the card draws `—` for it. The same reasoning makes every counter the
   producer could not read this tick `null` rather than `0` or `-1`. A
   counterexample pins the absent form as a failure. The pairing "null
   exactly when `bond` is false" (and `speed_mbps` null exactly when `leg`
   is `down`) is prose only, because the validator implements no
   conditionals (CD-24). It is a producer obligation the gate cannot check.
5. **There is no fabric key.** Every host would own a share of it and none
   would own it. The panel derives the uplink-lost state (every host
   `peers`, no host `udm`) from the per-host records, so there is no shared
   key to race on.

Two semantics the field list did not fix, and this CD fixes:

- `lfc` is the **primary (10G) slave's** Link Failure Count. It is not the
  bond-wide sum, because the backup leg's flaps say nothing about the link
  the card is about.
- `reach.peers` means **at least one** fabric peer answered. With "all",
  one peer down would paint every other host's column red, and the pill is
  meant to answer "is the fabric carrying my traffic".

**One field beyond the list**: an optional `nic` display label (`AQC113`,
`RTL8126`). The locked design draws it, muted, beside each host name. It is
optional, and a card without it draws nothing there.

**Producers write directly.** kpidash-client holds its own redis-py
connection and khlenv resolution for `kpidash:client:*`, and the new key
goes over the same connection. The Python wrapper would add a second Redis
client to a daemon that already has one. kpidash-client-win is assumed to do
the same, and its slice confirms it on cleo. Publisher conduct (rules.md)
binds them either way.

### Addendum (sprint 020) — clearing a reviewed warning: `kdash:net:ack:{host}`

kpidash WI 4143. Ken wants a yellow host column that someone has looked at to
be clearable, by time and by an explicit ack. Time already holds by
construction: yellow comes from the producer's 24 h deltas. The ack is a new
key, **additive** — `kdash:net:{host}` v1 is unchanged, and v1's exact-segment
parse skips the four-segment ack key the same way it skips `v2`.

**The ack is applied on the panel.** The WI named this as the decision. The
alternative, applying it in each producer, would keep the deltas meaning
"what matters" on the wire, but every producer — cleo's Windows client
(korg:4076) included — would then have to read a second key to compute a
field it publishes, and an ack would take effect only as fast as the slowest
producer's next tick. On the panel it lives in one place, and v1 already
carries everything needed: the record holds the counter baseline at ack time,
and the effective delta is `min(delta_24h, counter − ack)` (the live counter
itself after a reset). So an event after the ack is yellow again on the next
tick, an expired ack (`EX 86400`, the delta window) changes nothing, and an
ack never touches a red state. The contract is
[`kdash-net-ack`](../contracts/schemas/kdash-net-ack.schema.json).

### Second application (sprint 020) — `kdash:nas:{host}` v1

WI 3955 asked for exactly this decision's versioning rule before CD-27 existed
(it is where "a producer change must not silently blank a card" came from), so
the gratch NAS-health feed is CD-27's second application rather than a new
decision: the version is in the key, every value the source cannot supply is
present-and-null, and the feed carries what the panel draws. What is new is a
**projected source**: the producer reads gratch-ui's collector output rather
than the hardware, so the registry pins the mapping from every contract field
to its source field. The one ruling with an alternative: usage is the pool's
**usable** used/avail after parity, not raw `alloc`/`size`, because the bar
answers "how full is my NAS", and raidz parity is not data. The contract is
[`kdash-nas`](../contracts/schemas/kdash-nas.schema.json).

## CD-28 — Status feeds for a system of record: `kdash:korg:pulse` and `kdash:klams:status`, cadence-declared (sprint 023)

korg WI 4610, slice 2 of program korg:4619 (kpidash row 2). Ken picked a
combined korg + klams card for one 1×1 cell (mock-up "KORG + KLAMS"). The
standalone "KORG PULSE" and "KLAMS" cards on the same page show a fuller
field set. The brief asked for that fuller set to be contracted now, so that
a standalone card needs no version bump later. The contracts are
[`kdash-korg-pulse`](../contracts/schemas/kdash-korg-pulse.schema.json) and
[`kdash-klams-status`](../contracts/schemas/kdash-klams-status.schema.json),
each with a section in the [registry](../contracts/registry.md).

What is new, and why it gets a number rather than being CD-27 applied again:
these are the first feeds that **summarise a system of record** instead of
reporting a host. That raises four questions CD-26 and CD-27 did not answer.

1. **The keys.** `kdash:korg:pulse` joins CD-26's `kdash:korg:*` family as
   its first *built* key. It is a third key beside the two still-provisional
   ones, not one of them. `board` and `rate_of_fire` were sized for kfdc's
   panels, and the card needs neither whole: it needs one snapshot whose `ts`
   covers a count, three lanes, a per-project split and a series. CD-26's
   rule that one key is one consistent snapshot therefore argues for a key of
   its own. `kdash:klams:status` opens a `kdash:klams:` family on the same
   pattern. Both are three segments, single fixed keys, ts-owned and
   unexpired.
2. **The version is in the key, not the payload.** The brief suggested a `v`
   field. CD-27 already settled the question: a breaking change is a new key
   (`kdash:korg:v2:pulse`), which a v1 reader skips. A payload field is one
   every reader would have to check, and none of them would. So the contract
   has no `v` field. Under the additive rule a writer may still send one, and
   readers ignore it.
3. **Freshness is cadence-declared.** Each record carries the writer's
   `expected_refresh_s`. The reader greys the record once `ts` is older than
   that cadence plus a grace. This is `claude:limits`' per-gauge rule, now the
   default for status feeds, and the library has one function for it:
   `kdash_cadence_stale()`, with `KDASH_CADENCE_GRACE_S` = 60 s as the
   default grace. A fixed per-family window like `services`' 60 s would put
   the publisher's cadence in two repos. A declared cadence lets the
   publisher change it in one place. The field is **required**, because a
   record that does not state its cadence cannot be judged stale at all.
4. **The publisher copies, and says when it cannot.** CD-26's "copy, never
   re-derive" is extended to klams. `open` is korg's own `backlog` figure
   (`work_item_flow`, equal to `list_work_items`' `total`). `history` is that
   column day by day, so the headline and the line's last point cannot
   disagree. `health` is klams's own verdict. When klams does not answer, the
   publisher **still writes**: `health: "down"`, with every klams-sourced
   value null and both arrays empty. A fresh `down` therefore means klams is
   down, and an ageing `ts` means the publisher is. Without the `down` record
   the two would look the same. The weather collector publishes nothing on
   failure, and that is right for weather, where nothing downstream needs to
   tell those two cases apart. Here something does.

Four rulings with alternatives:

- **The `by_project` overflow is a count, `other_open`.** It is not an
  "other" pseudo-entry in the list. A pseudo-entry would be a project named
  by convention, which the card would have to special-case, and a real
  project could one day take that name. `other_open` also absorbs items with
  no project. With `projects`, the card can say how many projects the 24-entry
  cap left out. The overflow field is required even when it is 0, because a
  capped list must name its overflow (CD-26).
- **`last_ran_at` is required and nullable**, not optional as the brief
  suggested. CD-27 rule 4 applies: absence is indistinguishable from a
  dropped field, while null says "no source for this". The field exists at
  all because *wrote* is not *ran*. The mock-up's kubs0 scanner ran 28
  minutes before the page was drawn and last wrote three days earlier. Which
  of those the card should draw is WI 4612's question, and this contract
  carries both so that the answer needs no contract change.
- **`new_per_day` is required, and may be empty.** The brief marked it
  optional, but the same reasoning as `last_ran_at` applies. Sending `[]` is
  free for a publisher that keeps no series.
- **A cap in the reader truncates and flags. It does not reject.** The
  schema caps every array, and the gate holds every example to the caps. The
  C parser keeps what fits and sets `*_truncated`, as telemetry's `disks`
  and panelmode's `settings` already do. It keeps the **first** entries of a
  largest-first list and the **newest** entries of an oldest-first series,
  because a series cut from the end would lose today. A record one entry
  over a cap is still worth drawing.

**Where the writers live is not decided here.** CD-26 named korg-dash as the
korg publisher's default home and said the defaults may change when the work
is planned. Program korg:4619 filed the korg publisher in korg (korg:4616)
and the klams publisher in klams (korg:4617). Either way the direction is the
one CD-26 fixed: publisher → central → libkdash → panel. Both write through
`kdash-pub`, and `kdash` is already in both allowlists.

## CD-29 — `claude:limits` says "no five-hour window" with a flag, and every headline write states it (sprint 024)

kdashdata WI 4630, slice 6 of program korg:4619. On 2026-11-14 the oauth
usage endpoint returned `"five_hour": null` for Ken's account: no five-hour
entry anywhere, `limits[]` holding only the weekly windows (evidence on
kdeskdash WI 4623). The five-hour cap is reported removed on his plan and kept
on smaller ones. Ken's display ruling: with no five-hour window the cards draw
seven-day and the model-scoped window, and with one they draw as today. The
contract had no way to say it. `five_hour_pct` is required, so a writer could
only publish 0 (indistinguishable from an idle window) or a wrong number. The
live publisher was doing the second, copying seven-day values into the
five-hour fields.

**The representation is a new optional field, `five_hour_none` ∈ {0, 1}.**
1 means the source reports no five-hour window. It is a flag rather than
dropping `five_hour_pct`, because `five_hour_pct` is required. Removing it is
a breaking change (rules.md, Versioning), and every reader that predates this
change rejects the whole record without it, losing the seven-day gauge with
the five-hour one. So a no-window write still carries `five_hour_pct` 0. An
old reader draws a 0 % five-hour gauge, which is wrong in the honest
direction. A new reader knows better.

The flag names the *missing* window, not the present one, for two reasons:

- **A field written before this change is absent from the hash**, and that
  must read as "has a window": those writers' `five_hour_pct` is a real
  reading. With a `five_hour_present` flag, absent would have to mean
  present, which inverts the usual sense of absence.
- **A zeroed struct must not say "no window".** A rejected or unread record
  leaves `kdash_claude_limits_t` zeroed (`valid == false`). With
  `five_hour_none` that zero reads "not stated", so a caller that forgets to
  check `valid` still cannot confuse *unknown* with *no window*.

**Every headline writer states the flag on every headline write, in the same
HSET as `updated_at`.** `claude:limits` is one hash with several writers and
no TTL, so the leftover question is real: who clears a five-hour reading
another writer left behind? The answer is **the writer that observes no window
clears it.** It writes `five_hour_none 1`, `five_hour_pct 0` *and*
`five_hour_resets_at 0`. This is the single exception to "a source that does
not know the reset leaves it alone", because this source does know: there is
nothing to reset. A writer that observes a window writes `five_hour_none 0`
beside its real values, which clears a flag that an earlier no-window write
left behind. All three writer paths can tell which case they are in. The oauth
body's `five_hour` is null or an object, the statusline's `rate_limits` has a
`five_hour` or it does not, and a history sample has an `fh` or it does not.
No writer needs a "cannot tell" case, so none has to leave the flag alone. A
writer that loses the `updated_at` guard writes nothing, as before.

**The reader does not trust the writers to have cleaned up.**
`kdash_parse_claude_limits()` sets `five_hour_none` only when the value parses
as exactly 1, and when it is set it forces `five_hour_pct` and
`five_hour_resets_at` to 0 whatever the hash holds. A leftover therefore never
renders, even from a writer that predates this rule. Any other value (0,
absent, `true`, `2`, `1.0`) leaves the five-hour fields as published, because
"no window" must be a positive statement. The flag belongs to the headline
set and rides `updated_at`, so `kdash_claude_limits_stale()` already judges
it. An old no-window statement greys the card like an old reading does, and
is never an all-clear.

**The one gap is a writer that predates the rule.** If a pre-change writer
writes after a no-window write, its HSET leaves the `five_hour_none 1` flag in
place beside the five-hour value it just wrote, and a new reader zeroes that
value. The only such writer is today's `claude-pub.sh`, which is the one
copying seven-day values into the five-hour fields. Hiding its number is the
better failure, and the gap closes when kdeskdash WI 4623 deploys fleet-wide.

Rejected: dropping `five_hour_pct` in a `claude:limits:v2` key. That is a
second key for every writer and reader to move to, for a field a flag
handles additively. Also rejected: a sentinel value (`-1`) in `five_hour_pct`.
That changes the field's meaning, and old readers clamp it to 0 anyway, so
nothing would be gained.

## CD-30 — `kdash:calendar` carries concrete tagged days, and a window that misses today is its staleness (sprint 025)

kdashdata WI 4663, slice 1 of program korg:4669. kpidash's row 3 gets a 2×1
time and calendar card (mock-up A, 24-hour clock) that marks weekends, Ken's
days off, holidays and special days. The overseer decided the inputs before
this sprint: the tagged-days list lives in korg, holidays are US federal and
computed by rule with observed weekdays marked, and the feed carries concrete
dates. This decision is the wire shape.

**One provider-neutral key, `kdash:calendar`, ts-owned, no TTL, on central.**
It is not `kdash:korg:calendar`. The family under `kdash:korg:*` copies korg's
own figures (CD-26), and these are days, which a repo file could equally hold
(the alternative the overseer weighed). `kdash:weather:{loc}` set the same
precedent: name the content, not the source.

**The publisher expands; the reader compares strings.** Every entry is one
`YYYY-MM-DD`. Repeats, nth-weekday holidays and observed-weekday shifts never
reach the panel, so the C side needs no calendar arithmetic and no tz
database beyond knowing today's local date. An observed holiday is its own
entry whose name says `(observed)`, rather than a flag: the card shows a name
either way, and a flag would be a second way to say the same thing.

**Dates are America/Los_Angeles, named in the contract.** The fleet's Linux
hosts are `Etc/UTC` system-wide, so "local date" alone would be read as UTC by
exactly the programs this feed serves.

**The record states its own window.** `from` is the first of the current
month and `to` at least 90 days ahead. That makes absence meaningful: a date
inside the window with no entry is untagged, a date outside is unknown. It
also gives the feed its real staleness test. Tags change rarely and an hourly
publisher that misses a day has lost nothing, so an old `ts` is a muted hint
at most and never blanks the card. A window that no longer covers today is
stale, and the card falls back to an untagged grid.
`kdash_calendar_covers()` is that test, and `kdash_cadence_stale()` (CD-28)
still serves the hint, which is why `expected_refresh_s` stays required.

**One entry per date, carrying all its tags.** `off` is a required boolean.
`holiday`, `special` and `short` are optional strings, absent when there is no
such tag and never null or empty. CD-27's present-and-null rule is for a
value the producer could not measure; an untagged date is fully known, so
absence is the honest statement. `off` is required because a boolean is
always knowable, and `off: false` beside a holiday says something (Ken works
it).

**Bounds are sized to the card, not to the longest name in the world.**
`holiday` and `special` are at most 31 characters, which fits
`Martin Luther King Jr. Day` and `Independence Day (observed)`. `short` is at
most 12 characters. `days` holds at most 64 entries, roughly five times
what a 120-day window holds today. In C a cap truncates and flags, keeping
the **earliest** 64, because those include the month on screen. An entry that
is malformed, untagged or outside the window is skipped and counted. A
record whose window is missing, malformed or inverted is rejected whole,
because without a window no absence means anything.

**No `v` field**, following CD-28: the version lives in the key, and a
breaking change is `kdash:calendar:v2`. A writer may still send `v`, and
readers ignore it. WI 4663's sketch listed `v`; this is the one departure
from it.

**The reader's value cap rose from 8 KB to 16 KB.** A full record (64
entries, every string at its bound) is 9,378 bytes, and `VALUE_MAX` is a
clamp on a reply hiredis has already allocated, so raising it costs nothing.
`test_feed` measures the full record against it, as it does the korg pulse.

Rejected: a per-month key (`kdash:calendar:2026-11`). It moves the window
arithmetic into every reader and turns a month boundary into a missing key.
Also rejected: carrying weekends or every date with a tag set. That puts 120
mostly empty entries on the wire for a card that knows what a Saturday is.

### CD-30 addendum — Optional date ranges (sprint 034)

kdashdata WI 5240, proposal korg:5243, slice 1 of program korg:5246. Ken asked
on 2026-12-09 for one continuous border around a vacation on the
calendar card, and declined tagging those days as single days off. That is a
different kind of marking from a per-day tag, so it gets its own field.

The record may carry `ranges: [{start, end, kind, label?}, …]`. These were
decided before the sprint and are not reopened here:

- **Additive, not v2.** The top level is `additionalProperties: true`, so
  every existing reader ignores the field, as CD-31's `provider` and `waits`
  addenda did.
- **True dates.** A range keeps its real `start` and `end`, and the publisher
  lists every range that overlaps `[from, to]`. That is what lets one
  month's view know the border began in the month before; the reader clips with string
  comparisons, so CD-30's no-arithmetic rule holds.
- **Independent of `days`.** A range implies nothing about `off`.

Decided in this sprint, as the overseer left to the leg:

- **An unknown kind is skipped and counted,** not drawn as a neutral outline.
  `kind` is a closed enum (`vacation`) in the schema, so a new kind is a
  contract amendment, and an old reader that meets one counts it in
  `ranges_skipped` — the same treatment as a malformed `days` entry. A
  neutral outline would draw something nobody specified.
- **Overlap is allowed.** Each range is drawn on its own. Forbidding it would
  be a producer obligation the validator cannot check and that buys the card
  nothing: it already has to draw two ranges that touch.
- **At most 16 ranges,** the first kept past the cap, matching `days`'
  earliest-kept rule. 16 is several years of vacations inside a 90-day
  window. It adds 2,504 bytes to `kdash_calendar_t` (19,960 → 22,464), and
  the full-cap record, with every label 31 astral characters as `\u` escape
  pairs, is about 16.5 KB, well inside the 128 KB `VALUE_MAX`.
- **A range must touch the window.** One wholly outside it contradicts the
  record's statement of what it lists, so the reader skips and counts it, as
  it does a day outside the window. An inverted range is skipped likewise.
  A bad range never rejects the record: a decoration cannot blank the days.
- **The helper walks, it does not pick.**
  `kdash_calendar_range(cal, date, after)` returns the next range containing
  `date`, so an overlap is visible to the card rather than hidden behind
  "the first one wins". It is not gated on the window: a hit outside the
  window is true, because the range carries its true dates, but a miss there
  is unknown.

## CD-31 — `kdash:agents` carries activity stretches as bars, and a running bar reaches now only while the record is fresh (sprint 026)

kdashdata WI 4693, slice 1 of program korg:4699. kpidash's row 3 gets a 4×1
Agents card: a 24-hour timeline of agent sessions, host-coloured, with legs
hung under their overseer, ship marks, and yellow for a session waiting on Ken.
The overseer decided the inputs before this sprint: ksitrep records and
publishes, because every agent host's hooks already report to it; a bar is a
stretch of activity (short gaps merged), not a whole session; and the
leg-to-overseer link comes from the hook, not from agents remembering to say
so. This decision is the wire shape. WI 4693 proposed it, and it landed as
proposed except where noted.

**One fixed key, `kdash:agents`, ts-owned, no TTL, on central.** It is the
CD-30 family: one STRING of JSON, `ts` and a required `expected_refresh_s`
(60), no `v` (CD-28), version in the key. A provider-neutral name, as with
`kdash:calendar` and `kdash:weather:{loc}`: ksitrep writes it today, but the
content is sessions, not ksitrep.

**The record states its window.** `window_s` (3600..604800; 86400 for the
card) is required, and every bar that ended inside `[ts − window_s, ts]` is
listed, so a host with no bar there was idle rather than unknown. A record
without a window is rejected, like a calendar without one. A bar that began
before the window keeps its true `start` and the card clips it; the publisher
does not invent a start that never happened.

**A running bar's `end` is the publish time, and the reader owns "now".**
The card draws the now line from its own clock and clips every `end` to it.
While the record is fresh a `working` or `waiting` bar runs to now; once
`kdash_cadence_stale()` says the record is old it stops at its `end`. The
second half is this sprint's, not WI 4693's: without it a dead publisher
would keep stretching every running bar it last saw, which is the one way this
card could lie. `kdash_agents_bar_end()` carries the rule, so the card does
not re-derive it.

**Three states, closed.** `done`, `working`, `waiting`. `waiting` is "owes Ken
an okay or a decision", both of ksitrep's asking states, because the card
draws them the same yellow. Idle is not a state: an idle session's last
stretch is `done`. An unknown word skips the bar rather than guessing a colour
for it.

**Identity strings use the host-token charset; the label counts characters.**
`id` (≤ 23) and `host` (≤ 15) match `[A-Za-z0-9._-]`, the grammar every host
field in this repo already uses, so they can never need escaping. `name` is a
label and may be any UTF-8 (≤ 31 characters). Its C buffer holds 31 four-byte
characters, and the reader counts characters as the schema's `maxLength`
does, so a publisher that truncates by characters is never refused for its
bytes. The same sprint repaired `kdash:calendar`'s reader, whose `holiday`,
`special` and `short` buffers were sized in bytes and so skipped a
schema-valid name with an accent in it; they now hold their bounds in
characters too. Other feeds' bounded strings are ASCII by grammar or by their
writers.

**`parent` must name another overseer bar in the same record, or it is
dropped.** The bar is kept, the link cleared, and `parents_dropped` counted. A
dangling link happens normally when an overseer's stretch has aged out of the
window while its leg's has not, so it cannot reject anything. Requiring the
target to be `overseer` is this sprint's tightening of WI 4693, which said
"the overseer bar" without saying the reader checks it. The reader resolves
links after truncation and gives the slot as `parent_index`, so the card does
no lookup.

**At most 96 bars, and past the cap the newest are kept.** That is the
opposite of the calendar's earliest-kept rule for the same reason: what
matters is what is on screen, and the card's right edge is now. Duplicate ids
keep the first and skip the rest.

**The reader's value cap rose from 16 KB to 64 KB.** WI 4693 asked whether a
96-bar record fits 16 KB; it does not. Full-cap with ASCII names it is 22.6 KB.
And because the schema counts characters, a writer whose JSON encoder escapes
non-ASCII (Python's default) can spend 12 wire bytes on one astral character,
which takes the true worst case to about 55 KB. `test_feed` measures that
record. `VALUE_MAX` is a clamp on a reply hiredis has already allocated, so
raising it costs nothing. `kdash_agents_t` itself is about 21 KB (34 KB since sprint 033's `waits`), which the
header says, so a card on a small stack holds it statically.

Rejected: one bar per session with a list of gaps inside it. It moves the
merge rule, which the overseer already gave to the publisher, into every
reader. Also rejected: a per-host key. The card draws all hosts in one
timeline, and a leg's overseer is usually on another host, so a link would
have to cross keys.

### CD-31 addendum — Optional provider on each bar (sprint 029)

The v1 bar can carry a session provider. The producer vocabulary matches
ksitrep (Claude, Copilot CLI, Codex, Other) as lowercase wire values
`claude`, `ghcp`, `codex`, `other`. Publishers normalize unknown providers
to `other`. Provider-aware readers also use `other` for absent or
unrecognized values and keep the bar. The field plays no part in
freshness or in resolving the parent.

Sprint 030 (korg:4950) taught the C reader the field:
`kdash_agent_bar_t.provider` is a `kdash_agent_provider_t`, OTHER (0) for an
absent, non-string or unrecognized value, with
`kdash_agent_provider_from_str()` / `_str()` for the words.

### CD-31 addendum — Optional waits on each bar (sprint 033)

kpidash WI 5050, proposal korg:5053. A bar is a stretch of activity, and the
publisher bridges gaps inside it: gaps under 30 min always, and an overseer's
longer gaps whenever its legs' lifetimes cover them. So a bar can span hours in
which nobody worked. The 2026-11-24 Kwebi overseer is the case that prompted
this: one bar from 21:00 to 09:10, about 40 minutes of work, and both it and
its leg idle from 21:31 to 08:15.

Each bar may carry `waits: [[start, end], …]`, the stretches inside it where
neither the session nor any of its legs was working. The rules are these:

- **Additive.** It is optional on the v1 bar, so every existing reader
  ignores it and the key stays `kdash:agents`. A bar's `start`, `end`,
  `parent` and `id` mean exactly what they did before. Waits do not split a bar.
- **At least 30 min each** (1800 s, `KDASH_AGENTS_WAIT_MIN_S`). That is the
  publisher's own merge gap, so a shorter pause is already invisible, and
  the 5–10 min pauses between turns are not interesting. Ken pre-approved
  60 min if 30 proves noisy (WI 5050 comment). That is a publisher-side
  constant, and it stays inside this rule.
- **Inside the bar, sorted, not overlapping**, and **at most 8 per bar**,
  the newest kept, because the C record is held statically. 8 waits took
  `kdash_agents_t` from about 21 KB to about 34 KB.
- **No idle versus owes-you distinction.** The publisher's store logs only
  the transitions into and out of `working`, so a past gap cannot tell an
  `okay` or `decide` from an idle session. A running bar's `waiting` state is
  unchanged.
- **The C reader skips a bad pair, never the bar.** A pair that is not two
  stamps, is under 30 min, lies outside its bar, or starts before the
  previous kept wait ends is counted in `waits_skipped`. A `waits` that is not
  an array counts once. This is rules.md's "a malformed optional is absent",
  applied per pair, because each wait stands alone.
- **VALUE_MAX went from 64 KB to 128 KB.** The largest record the schema
  allows, with 96 bars, every string at its bound, astral names as `\u`
  escapes, and 8 waits per bar with full-precision stamps, is about 85 KB. The
  cap is a clamp on a reply hiredis has already allocated, so raising it costs
  nothing, as it did the first time.

Rejected: splitting a bar at each wait. That moves leg links and parents,
which hang on bar ids, and it makes one session read as many on the card. It
is exactly what the merge rule exists to prevent.

## CD-32 — A service card's layout rides the same key as optional fields, and the border stays the reader's (sprint 028)

kdashdata WI 4846, slice 1 of program korg:4855. Ken wanted status cards that
carry several lines, starting with `argus`, and left the shape to the agent.
`kpidash:services:{name}:{host}` gains three optional fields: `title`,
`lines` (at most 8, each a bare string or `{t, size, align, color}` with
`size` ∈ S/M/L, `align` ∈ L/C/R, `color` `#rrggbb`) and `span` ∈ {1, 2}.
The schema is the authority for the shape. The decisions are these:

- **Same key, additive.** The schema already had `additionalProperties: true`,
  so every reader that predates this ignores the new fields and keeps drawing
  `text`. **`text` stays required.** It is the fallback for those readers and
  for a reader that finds `lines` malformed.
- **The client gets coarse words, not a layout engine.** Three sizes the
  reader maps to fonts it already has, three alignments, a hex colour. No
  fonts by name, no pixel positions, no markup inside strings, no newlines
  inside a line.
- **The border colour is not client-controlled.** It stays a function of
  `state` and freshness on the reader's side, so a dead publisher still goes
  red whatever its last record asked for.
- **A malformed `lines` is dropped whole, and the record survives.** That is
  rules.md's "a malformed optional is absent", applied at the array: one bad
  element voids every line, because seven of eight lines, or a line with one
  style quietly defaulted, is a layout nobody wrote. `kdash_parse_service()`
  then reports `n_lines` 0, and the card reads `text`. A card that vanishes
  is worse than one that reads plainly.

Rejected: a magic code inside `text`. No honest schema can parse it, and it
shows as garbage on every reader that has not learned it. Also rejected: a
second key family. That means two discovery scans, two freshness rules and two
eviction paths for what is one card.

## CD-33 — Codex limits windows are identified by duration (sprint 029)

WI 4936, proposal korg:4945 in program korg:4951. `codex:limits` is a named
namespace exception so the Codex subscription reading can sit beside
`claude:limits` on central Redis. It is a v1 hash with no TTL. The
[schema](../contracts/schemas/codex-limits.schema.json) describes decoded
values. Both publisher wrappers recognize the namespace.

- Map 300 minutes to `five_hour_*` and 10080 minutes to `seven_day_*`
  regardless of the upstream slot or plan label. Plus typically reports
  both. Pro (`prolite`) can report only a weekly window in the primary slot.
- Write all required fields in one HSET. For a confirmed absence of the
  300-minute window, write `five_hour_none=1`, `five_hour_pct=0` and
  `five_hour_resets_at=0`, replacing any earlier five-hour reading. With a
  five-hour window, write `five_hour_none=0`. An unusable or incomplete
  sample leaves the last valid observation to age. The field relationship
  is a producer obligation under CD-24.
- `updated_at` is the sample's observation time. Use it with
  `expected_refresh_s` and reader grace for freshness. `host` and `source`
  record provenance, with `rollout` as the rollout writer's source label.
- `plan_type` is optional display metadata. The v1 feed projects the
  subscription windows. Upstream limit IDs, credits and reached-limit
  reasons are outside that projection.
- **The C reader** (sprint 030, korg:4950): `kdash_parse_codex_limits()`
  requires every field the schema requires — a record missing one is
  rejected whole, never half-read, because a reader that defaulted a missing
  `five_hour_none` would be guessing exactly what the writer must state. A
  rejected record is "unknown" (`valid == false`), never "no window".
  `kdash_codex_limits_stale()` is `kdash_cadence_stale()` on `updated_at`.

## CD-34 — Codex sessions mirror `claude:session`, and Codex says `awaiting` itself (sprint 031)

WI 5054, proposal korg:5058. `codex:session:{host}:{sid}` is the third
session family on central, beside `claude:session` and `ghcp:session`. The
[schema](../contracts/schemas/codex-session.schema.json) and the registry's
source table carry the detail; the decisions are these.

- **CD-21 applied again.** Same field names, meanings, required pair, TTL
  and DEL-on-end as `claude:session`, so one parser and one attention ladder
  cover all three families. A Codex-specific shape would describe Codex better
  and double every consumer for it.
- **The `codex` namespace widens from limits to sessions.** CD-33 opened it
  as a named exception for `codex:limits`; a second key in an exception that
  already exists needs no new one, and both allowlists already carry `codex`.
- **Activity is what the hooks observe, and Codex observes more than
  Copilot.** `UserPromptSubmit` → `working`, `Stop` on a root turn →
  `awaiting`, `SessionStart` → `awaiting`, `PreToolUse`/`PostToolUse` refresh
  `ts` without changing `status`, `SessionEnd` → DEL. `blocked` is held back
  until `PermissionRequest` is seen firing live; the enum keeps it, as
  `ghcp:session`'s does, so filling it later changes no schema.
- **No field is invented to fill a gap.** `title` has no Codex source and is
  absent; `model` is Codex's own id, verbatim. `started_ts` comes from the
  UUIDv7 session id, which is better than a state file: it survives resume.
- **`ts` is bounded at 1e11**, as every new family's is (CD-21's note): the
  publisher's clock is in seconds, and the bound catches a writer that is not.

**Ken's rulings** (2026-12-03, korg:5058 comment 5292, "Take both"): the
activity set above, and the writer.

- **The writer is a `hook` mode in kdeskdash's `codex-pub.sh`**, beside its
  `poll` mode — the family's existing shape (`claude-pub.sh`, `ghcp-pub.sh`),
  run as its own command per hook event so its `SessionEnd` DEL has the whole
  3 s Codex allows. Rejected: writing from ksitrep's Codex hook (four events
  only, so no heartbeat and no `blocked`; its `SessionEnd` already spends
  ~2.9 s of the 3 s clamp; and it would put a dashboard feed in the SITREP
  daemon's repo), and a timer poller over rollouts (no events, timer lag, no
  prompt DEL).
- **The cost the ruling accepts:** `~/.codex/hooks.json` is one file that
  ksitrep's recipe writes whole and whose trust seeding covers only its own
  hook, so the installer has to compose two owners' entries and seed trust for
  both, and cleo's copy is edited and re-approved by hand. Those are ksitrep
  and k-homelab slices, not this repo's.
- The writer was not yet built when this was decided; sprint 032 updated
  the registry to name it as built (below).

### Amended, sprint 032 — `blocked` measured, the writer built

Proposal korg:5166.
kdeskdash sprint 051 (korg:5158) built the `hook` mode, shipped in kdeskdash
publisher 2.8.0, and probed it with a local stub model provider. The probe
saw `PermissionRequest` fire on codex-cli 0.173.0 in the interactive TUI with
`-a on-request`: after `PreToolUse`, before the approval prompt, with the
turn held there. That is the condition this decision set for writing
`blocked`, so the writer now writes it.

- **One refinement to the activity rule above.** The `PostToolUse` of the
  approved command writes `working` again. It is the one tool event that
  changes `status`; without it `blocked` would stick for the rest of the
  turn. Every other `PreToolUse`/`PostToolUse` still only refreshes `ts`. The
  overseer accepted this on review (korg:5158 comment 5304), and Ken was told.
- **A denial fires nothing** until `SessionEnd`, so a refused session reads
  `blocked` until its next prompt and ages on the reader's ladder. `codex
  exec` never requests approval and never writes `blocked`.
- **A subagent shares its parent's `session_id`.** Its payloads carry
  `agent_id` / `agent_transcript_path`, which is what the root-turn filter
  drops; without the filter a worker would overwrite its parent's record.
- The writer is published, and **installed on no host yet**: the
  `hooks.json` installer (ksitrep, korg:5159) and the host installs come next.
  The schema's `status` description and the registry carry the detail. No
  field, enum or bound changed, so the schema stays v1.

## CD-35 — A record may carry drawing primitives: `kdash:signal:panel`, words finished and a scene the reader draws without knowing what it is (sprint 036)

kdashdata WI 5402, in program korg:5409. the-signal (a game running on
kubsdb) has a panel in kpidash's footer rotation. Its writer shipped first,
in the-signal sprint 004 (korg:5390), and was live on central before this
contract existed, so the key was off-contract for a few hours. The contract
is [`kdash-signal-panel`](../contracts/schemas/kdash-signal-panel.schema.json),
with a section in the [registry](../contracts/registry.md).

What is new here, and why it gets a number: every earlier feed carries
**data**, and the reader decides how it looks. This record also carries
**drawing primitives** — lines, rings, dots and texts in moving layers — and
the reader decides nothing about what they depict. That raises questions no
earlier decision answered.

1. **Why primitives at all.** The picture changes with every act of the game.
   If kpidash drew each act from data, every act would be a kpidash release,
   and the game would be blocked on a dashboard. With a scene the next act is
   a function in the-signal's `panel.rs` and nothing else. The cost is that
   the vocabulary is fixed: no perspective, and nothing that changes faster
   than the feed. A new primitive is an optional field, which readers skip
   until they learn it (rules.md, additive evolution).
2. **The words stay data.** The header, headline, ruler and log line arrive
   finished ("15.8 years"), and the reader only lays them out for the width
   it has. They are the half that must read from across the room, and layout
   is the reader's job.
3. **Limits are contract, and the record has a byte limit.** 32 layers, 16 of
   each primitive per layer, 128 numbers per `p`, 256 characters per text,
   and 16 KB per record. The byte limit is what makes a C reader cheap: it
   bounds the total numbers (each takes at least two bytes of JSON) and the
   total text, so the parsed scene fits fixed pools instead of every cap
   multiplied out. Every cap as a fixed array would be over 1 MB
   (32 × 16 × 128 floats for lines alone is 256 KB). With pools it is one
   struct of **90,312 bytes** on x86_64 and aarch64, measured for the Pi;
   the densest record the limit allows, 7,168 numbers in 16,162 bytes, fits
   the 8,192-number pool (test_payload). A record over 16 KB is rejected as
   off-contract — the reader's `VALUE_MAX` (128 KB) would otherwise accept it.
4. **Two obligations the validator cannot check** (CD-24 has no arithmetic):
   `gauge.at <= gauge.of`, and an even length for every `p`. The reader does
   not trust either. It clamps `at` to `of` (`gauge_clamped`) and skips a
   primitive with an odd `p`, so a writer bug is drawn safely rather than
   read past the end of a ruler or a coordinate list.

Three rulings with alternatives:

- **libkdash parses the scene** (Ken, 2026-12-12, proposal korg:5406 comment
  5609). The alternative was a contract only, with kpidash parsing the scene
  itself. That would have been faster here and the first feed kpidash parsed
  outside libkdash; the limits are contract, and a parser that enforces them
  belongs beside the schema.
- **Fixed pools, not a caller arena or a visitor callback.** An arena would
  make every caller size and own a buffer for a bound the contract already
  fixes. A visitor would draw before the record had been checked whole, so a
  record rejected at its last field would already be half on screen. One
  fixed struct, held statically, is the shape every other reader here has.
- **Rejection stops at `scene.layers`.** A bad top-level field rejects the
  record, as everywhere. Below it, a malformed layer or primitive is skipped
  and counted, and past a cap the first entries are kept and flagged —
  CD-28's "truncate and flag, do not reject", because one bad dot is not a
  reason to blank the panel. Past 32 layers the **first** are kept, which
  are the rearmost, so it is the frontmost that are lost. Keeping the last
  instead would drop the background a front layer is drawn over, and no
  choice is right for every scene; first-kept is what every other list here
  does, the writer sends a handful, and `layers_truncated` says when it
  happened.

Staleness is CD-28's: the writer declares `expected_refresh_s` (15 s) and the
reader calls `kdash_cadence_stale()`. A stale record is drawn still and dim,
with NO SIGNAL in the header, and never blanked. The key is in the `kdash`
namespace, so neither publisher allowlist changed; the writer does not use
`kdash-pub` anyway.

## Open questions

- **OQ-2 — Redis ACL writer/reader split** (see CD-2).
