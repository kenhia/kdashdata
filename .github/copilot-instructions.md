<!-- kproject:begin — managed by kprojects; do not edit inside this block -->

## kproject conventions

This project uses the kproject minimal harness
(<https://github.com/kenhia/kprojects>). Keep context small; prefer doing
over ceremony.

### Layout

- `sprints/` — the project's evolution, one record per PR-sized unit of
  work (a "sprint")
  - `planning/` — planning docs; at minimum `roadmap.md` (the general plan)
  - `review/` — more formal reviews as the project matures
  - sprint records: `###-<short-name>.md` for small projects, or a
    `###-<short-name>/` directory of files for larger/more formal ones
  - a sprint record is one informal narrative: goal, decisions, what
    shipped, follow-ups — written during the sprint, not after
  - projects that deploy end the record with a `## Deployed` section:
    what shipped, where, when, and what was verified live — appended
    after the deploy, not predicted before it
- `docs/` — project documentation, architecture, usage
- `.scratch/` — git-ignored scratch space for user or agent ephemera;
  use it instead of /tmp
- `justfile` — dev recipes; default recipe is `@just --list`; `just check`
  runs the CI gates; `just deploy` (or variants) if the project deploys
- `.env` — git-ignored; tokens and environment vars

### Workflow

- One sprint ≈ one PR. Sprint proposals and work items are managed in
  `korg`; durable cross-project knowledge goes in `klams`.
- Mark each work item resolved as its work completes — don't batch the
  resolutions into sprint-ship. A proposal's progress should be readable
  while the sprint is running, which is the only time it is useful.
- If the korg or klams MCP tools are unavailable in your session, say so
  up front — don't silently work around missing infrastructure.
- A few projects share contract surfaces with siblings and have a
  **guiding plan** constraining how those change; most have none, and one
  grep is the whole cost of finding out. Grep the `index.md` routing
  table in `kai:~/src/tools/cross-project-planning` — a local path on
  kai, read through kaed from any other host (`root: "kai:src"`, path
  `tools/cross-project-planning/…`); don't clone a second copy. Not
  listed → nothing applies. Listed → read the mapped plan folder before
  planning sessions and before changing a contract surface it names, and
  amend the plan in the same ship when what you build diverges from it.
- TDD preferred: write the failing test first when practical.

### Tooling preferences

- No stack the harness could name, so `just check` is yours to write. Ask
  what this repo can actually get wrong — a documents repo's failure mode is
  a stale cross-reference, not a type error
- Add no dependency to make a gate: a stdlib script or a shell one-liner
  keeps a repo that had no dependencies still having none
- Skip what isn't yours to verify — external URLs, machine-local paths
- **Negative-test it.** Plant the error the gate exists to catch and watch it
  exit 1. A gate never seen to fail is not a gate, and the seeded placeholder
  fails on purpose until you replace it
- License is MIT unless specifically directed otherwise

<!-- kproject:end -->

## Project

kdashdata owns data movement for the homelab's LVGL dashboards — kpidash and
kdeskdash (kstudiodash was the third until kstudio left the homelab on
2026-10-20). Three deliverables, in priority order: (1) the
documented Redis feed contracts (JSON schema files are the machine-readable
source of truth; prose docs stay consistent with them); (2) a shared C
consumer library the dashboards link (data model + freshness only, no
rendering; aarch64 and x86_64); (3) thin publisher wrappers, Rust and Python.
The dashboards and their publisher daemons live in their own repos and
consume this one — nothing here runs as a service.

Status: contract v0 landed (sprint 001, korg:1733); the shared C consumer
library landed (sprint 002, korg:1751); the publisher wrappers landed
(sprint 003, korg:1752). The CD-7 relocation program (korg:1755) is
**complete**: `kdash-pub` distribution through the package store (sprint 004,
korg:1764), then the close-out that retired `claude:*`'s old home, flipped the
registry and landed the family's schemas (sprint 005, korg:1754). Since then
the library grew the readers and feeds its consumers were blocked on — typed
`claude:*` readers (sprint 006, korg:1784), the `kdash:panel:<host>` control
feed (sprint 007, korg:1817), the `kdash:stale:<host>:<deployer>` feed for
intermittently reachable hosts (sprint 008, korg:1915), and the shared
apartment-temperature bands plus the counted-reader contract (sprint 009,
korg:2217). The publishers then joined the fleet's per-host secrets file, ahead
of the per-user files CD-12 shipped with (sprint 010, korg:2427 — one slice of
the simplify-secrets program korg:2440), and komarchy — the laptop, which had
been in no deploy target and was ten days behind on `kdash-pub` — became one
and got that build (sprint 011, korg:2679). Most recently the contracts the
kxeneon Agents panel is blocked on landed, code-free: `kdash:agentact` — a
process monitor's verdict on an agent, the first family keyed deliberately to
join `claude:session` (CD-20) — and `ghcp:session` for Copilot CLI, a new
family outside the `kdash:` namespace by named exception and mirroring
`claude:session` field-for-field so every consumer's ladder applies unchanged
(CD-21) (sprint 012, korg:2747 — slice 3 of the Agents-panel program
korg:2751). That contract then caught the publishers out: 012 legalised `ghcp`
in the schema, the registry and the rules and taught neither `NAMESPACES`
allowlist, so every `ghcp:*` write was refused as off-contract while the
contract called it legal. Sprint 013 (korg:2788, slice 3.5) taught both sides
and added the gate that compares them — `check-docs` now holds
`contracts/registry.md`'s families against both publisher allowlists in both
directions, which is the one check neither per-language gate could ever make.
Most recently, sprint 014 (korg:2931) opened the Redis-consolidation program
(korg:2935, five servers to two) with its contract slice: CD-8 amended so the
cleo↔rpidash2 `kvscf:*` exchange lives on central while the kwork pair keeps
its own instance and password, and the panel-control family grown two siblings
— `kdash:panelmode:{host}` and `kdash:panelshot:{host}`, one family per verb
(CD-22) — so a panel with no local Redis can still be switched, configured and
screenshotted. CD-23 records what that makes the fleet password. Sprint 015
(korg:2978) then closed the gap between what the contracts say and what
anything enforces: every schema now carries `examples` it must accept and
`x-counterexamples` it must reject, run by a stdlib validator in `just check`
that refuses any keyword it cannot check (CD-24); `kdash-pub` grew the `get`
and `scan` verbs the `kdash:stale` read-modify-write needed, in both wrappers,
with absence as a distinct exit code so an unreachable Redis is never read as
an all-clear (CD-14 amended); and the repo finally declares its deploy in
`.sprint-deploy`, behind a self-skipping `publish` whose version comes from the
binary's own inputs rather than `HEAD`, so a contract-only sprint no longer
churns four hosts. Sprint 016 (korg:3046) made two claims the
repo had been making on trust actually checkable. The counted readers' `-1`
contract — read did not complete, `out` zeroed, `*skipped` 0 — was
untestable, because triggering it means losing the endpoint mid-SCAN on a
Redis three dashboards read; `kdash_feed.c`'s I/O now sits behind four
function pointers so `tests/test_feed.c` can fail the Nth read, which is a
deliberate narrowing of CD-10 and found on its first run that all three
readers returned `-1` from the SCAN-failure path without zeroing `out`.
And `kdash-pub endpoint` opens a socket without issuing a command, so
`--no-auth` exited 0 against a Redis that requires a password; `endpoint` is
unchanged and documents that edge, while the new `check` verb round-trips a
PING — 0 accepted / 1 khlenv says nowhere / 2 could not ask (CD-25).
Most recently sprint 017 (korg:3146, slice 5 of the kimac onboarding program
korg:3148) gave `kdash-pub` its third platform. `kdash-pub-arm64-darwin` is
built natively on kimac and published under the same version as linux and
windows. `just publish` wakes the sleeping Mac with a magic packet from kai
and holds it awake under `caffeinate` for the build; it gets a git bundle and
a vendored crate tree, so it needs no checkout and no khlenv credential. If
kimac cannot be woken, linux and windows still ship, and `publish-darwin`
catches darwin up without moving `latest` (CD-13 amended).
Most recently sprint 018 (korg:3233, a low-hanging-fruit slice of korg:3245)
folded the knarr stand-ins back: `scripts/install-cleo.ps1`, `deploy-cleo`,
`deploy-komarchy` and `deploy-all` are gone, and one `just deploy` reaches all
four publisher hosts through knarr's `--host-windows cleo` and
`--host-optional komarchy`, which prints SKIPPED for a shut laptop and still
exits 0. The same sprint listed kpidash 023's optional `availability:
"intermittent"` in the client-health schema, and it recorded CD-26: korg data
reaches a dashboard as a provisional `kdash:korg:*` feed on central, written by
a publisher that reads korg's rollups, and no panel ever calls korg directly.
Most recently sprint 019 (korg:4065, slice 2 of the network-health card
program korg:4068) landed `kdash:net:{host}` v1, code-free: one host's own view
of the 10G fabric (leg, speed, bond, primary-slave LFC, rx errors, UDM/peer/WAN
reach and RTT, throughput, recent drops), expiring like the host cards, field
names pinned with `kdash:net:v2:{host}` as the only route for a breaking
change, and cleo's no-bond counters required-and-null rather than absent
(CD-27). The same sprint widened `just deploy` to every kdash-pub host, adding
kbook2, kimac, thrall and thrall-arch as `--host-optional` (WI 4003).
Most recently sprint 020 (korg:4152, a slice of low-hanging-fruit program
korg:4162) retired the `kstudiodash` namespace with its host — refused by both
allowlists, marked `retired` in a new Status column of the registry's
dashboard-local table that `check-docs` now reads — and registered three
contracts code-free: `kdash:update:{host}:{kind}`, a presence-owned flag per
kind of update issue (CD-18's second family); `kdash:nas:{host}` v1, gratch's
ZFS pool and disk health projected from gratch-ui's collector with the field
mapping pinned in the registry (CD-27's second application); and
`kdash:net:ack:{host}`, the 24 h ack that clears a reviewed network-card
warning, applied on the panel rather than in each producer (CD-27 addendum).
Sprint 021 (korg:4575) then registered `kdash:weather:{loc}` v1, code-free:
outdoor conditions, sun times and a daily forecast for kpidash's filler card,
provider-neutral by design (the kweather collector classifies into a closed
`cond` set), ts-owned, with no new CD — it is CD-27 applied a third time.
Sprint 022 (korg:4598, slice 3 of program korg:4599) removed the
kpidash-internal keys nothing reads or writes any more — activities, repos,
fortune, and the `graph` / `fortune_dev` commands — from the registry, after
kpidash sprints 032 and 036 removed their readers and last writers.
Sprint 023 (korg:4615, slice 2 of program korg:4619) contracted the two feeds
behind kpidash's korg + klams card, this time with code: `kdash:korg:pulse`
(korg's backlog, lanes, a 24-capped per-project split whose overflow is named
in `other_open`, and a 30-day series) and `kdash:klams:status` (health, corpus,
scanners with wrote *and* ran, subsystems, queue, backup), both v1, ts-owned
and cadence-declared through `expected_refresh_s` (CD-28). libkdash gained
`kdash_korg_pulse()` and `kdash_klams_status()`, their parsers, and
`kdash_cadence_stale()`.
Sprint 024 (korg:4633, slice 6 of program korg:4619) let `claude:limits` say
that the source reports no five-hour window, which Ken's plan no longer has:
an optional `five_hour_none` 0/1 flag stated on every headline write, with
`five_hour_pct` still written (as 0) so old readers keep a valid record. The
writer that observes no window zeroes the five-hour fields; the reader zeroes
them too, and exposes `five_hour_none` in `kdash_claude_limits_t` (CD-29).
Sprint 025 (korg:4666, slice 1 of program korg:4669, kpidash row 3) contracted
`kdash:calendar` v1 with code: the tagged days for kpidash's time and calendar
card (Ken's days off, holidays, special days), already expanded by the
publisher to concrete America/Los_Angeles dates, one entry per date carrying
all its tags, inside a stated `from`..`to` window. A window that no longer
covers today is the feed's staleness; an old `ts` is a muted hint at most and
never blanks the calendar (CD-30). libkdash gained `kdash_parse_calendar()`,
`kdash_calendar_covers()`, `kdash_calendar_day()` and `kdash_calendar()`, and
the reader's value cap rose to 16 KB for the largest record.
Sprint 026 (korg:4696, slice 1 of program korg:4699, kpidash's Agents card)
contracted `kdash:agents` v1 with code: the last 24 hours of agent sessions as
bars (stretches of activity, not whole sessions), each with host, name, start
and end, a `done`/`working`/`waiting` state, ship and overseer flags, and an
optional `parent` hanging a leg from its overseer's bar. A running bar's `end`
is the publish time; the card runs it to now only while the record is fresh
(CD-31). libkdash gained `kdash_parse_agents()`, `kdash_agents()`,
`kdash_agents_bar_end()` and the state helpers; the value cap rose to 64 KB,
and the calendar reader's name bounds now count characters, not bytes.
Sprint 027 (korg:4824, a relay from k-homelab sprint 132) brought the
`kdash:update` registry entry up to date: its writer, k-homelab's
`bin/update-flag`, shipped on 2026-11-18, together with two new kinds,
`approval-awaiting` and `overdue`. The reader is kpidash's update card. The
change is docs only; the vocabulary stays open and no CD changed.
Sprint 028 (korg:4851, slice 1 of program korg:4855) let a
`kpidash:services` card carry several lines: optional `title`, `lines` (at
most 8, each a string or `{t, size, align, color}`) and `span` (1 or 2) on the
same key, with `text` still required as the fallback. A malformed `lines` is
dropped whole and the card reads `text`, and the border colour stays the
reader's (CD-32). `kdash_service_t` gained the fields.
Sprint 029 (korg:4945, program korg:4951) specifies the duration-keyed
`codex:limits` hash on central (CD-33) and adds optional `provider` on
`kdash:agents` bars (CD-31 addendum).
Sprint 030 (korg:4950, program korg:4951) gave libkdash the readers for both:
`kdash_parse_codex_limits()` and `kdash_codex_limits_stale()`, and
`provider` on `kdash_agent_bar_t`, for kpidash's usage card and Agents
Timeline marker.
Sprint 031 (korg:5058) contracted `codex:session:{host}:{sid}` v1:
`claude:session`'s field set again (CD-34, CD-21 applied a second time), with
`awaiting` observable from Codex's `Stop` hook and `blocked` held back until
`PermissionRequest` is seen live. Ken chose the writer, kdeskdash's
`codex-pub.sh hook`.
Sprint 032 (korg:5166) brought CD-34 up to the built writer, code-free:
kdeskdash 051 saw `PermissionRequest` fire live, so `blocked` is now written,
and the approved command's `PostToolUse` writes `working` again, the one tool
event that changes `status`. The registry names the writer as live since
kdeskdash publisher 2.8.0, installed on no host yet, and records that a
subagent shares its parent's `session_id`.
Sprint 033 (korg:5053, kpidash WI 5050) adds optional `waits` on
`kdash:agents` bars (CD-31 addendum): `[start, end]` stretches of at least
30 min inside a bar where the session and its legs did no work, at most 8
per bar. libkdash reads them into `kdash_agent_bar_t.waits`, and VALUE_MAX
doubled to 128 KB to hold the largest record that allows.
Sprint 034 (korg:5243, slice 1 of program korg:5246) adds optional `ranges`
on `kdash:calendar` (CD-30 addendum): `{start, end, kind, label?}` runs of
dates, inclusive and carrying their true dates even outside the window, so
the card can draw one border around a vacation. `kind` is a closed set
(`vacation`); an unknown one is skipped and counted, overlap is allowed, at
most 16. libkdash reads them into `kdash_calendar_t.ranges`, and
`kdash_calendar_range()` walks the ranges containing a date;
`sizeof(kdash_calendar_t)` is now 22,464 bytes.
Sprint 035 (korg:5253, inserted into program korg:5246) took personal data
back out of that addendum, code-free in behaviour: the schema examples,
tests and prose now use a made-up range (2027-01-27..2027-02-05) and say
"a vacation", and sprint 025's calendar fixtures got the same treatment,
because personal names and dates stay in korg and fixtures use made-up
ones (korg WI 4664).
Sprint 036 (korg:5406, program korg:5409) contracted the-signal's panel,
`kdash:signal:panel` v1, with code: finished words plus a `scene` of lines,
rings, dots and texts in moving layers, the first record that carries
drawing primitives (CD-35). Limits are contract, 16 KB per record included,
and the parser enforces that limit so the scene fits fixed pools:
`kdash_parse_signal_panel()` and `kdash_signal_panel()`, one 90,312-byte
struct. A bad top-level field rejects the record; a bad layer or primitive
is skipped and counted. the-signal's draft copy is gone (the-signal
`82aebe1`).
See `docs/architecture.md` (decisions
CD-1…CD-35, open questions OQ-n), `contracts/rules.md`,
`contracts/registry.md`, `include/kdash/kdash.h` for the consumer API, and
`publishers/README.md` for the publish side and the version-and-skip rule.
Next: kpidash's lamp panel draws `kdash:signal:panel` (kpidash WI 5405);
korg stores tagged ranges and publishes `ranges` (korg:5244), then
kpidash's calendar card draws the border (korg:5245); kpidash's service card draws the multi-line fields (korg:4853), then
argus publishes them (korg:4854); ksitrep's activity spans and `kdash:agents` publisher (korg:4697) and
kpidash's Agents card (korg:4698); kpidash's producer and card for the network feed
(korg:4066), the ack and the
restart fix (korg:4158), and cleo's producer (korg:4076); the writer and card
for the NAS feed (kpidash WI 3956); the rest of program
korg:2935 — kdeskdash folds rpidash2's pair Redis into central (korg:2932),
then panel state to a file and commands from central (korg:2933), then
k-homelab retires the three servers (korg:2934). After that: kdeskdash's
Copilot publisher, unblocked by 013 (korg:2755) and the k-homelab recipe behind
it (korg:2756); or kdeskdash adopting the `claude:*` readers (korg:2218, work
item 1783).

This line is gated: `scripts/check.py` fails if it does not name the
newest `sprints/` record, so a sprint cannot ship leaving it behind again
(it had been four sprints stale — work item 1928). Since sprint 016 the same
check covers `.github/copilot-instructions.md`, whose own copy of this section
had been stale since sprint 001 precisely because nothing looked at it.

Conventions and constraints:

- Shared/cross-dashboard data goes to the central Redis; dashboard-specific
  data goes to a Redis local to that dashboard's host. No distributed Redis.
- No big-bang key renames: contract v0 documents today's keys as-is; new
  feeds land under the new namespace; old feeds migrate opportunistically.
- Endpoint discovery is khlenv's job — contracts define stem variables,
  never hardcoded endpoints.
- Language wrappers beyond Rust/Python are deliberately deferred until a
  real consumer exists.
- korg project: kdashdata. Read first: `sprints/planning/roadmap.md`, then
  `docs/` and `contracts/` once sprint 001 lands.
- `just check` is four gates: `check-docs` (python3 stdlib only,
  `scripts/check.py` — every JSON file parses, every relative markdown link
  resolves, every schema is listed in the registry **and validates its own
  `examples` and `x-counterexamples`** via `scripts/jsonschema_mini.py`
  (CD-24), the registry's families match both publisher allowlists, every
  `.ps1` is pure ASCII, and both orientation files' Status lines — this one
  and `.github/copilot-instructions.md` — name the newest sprint
  record), `check-python` (the
  Python wrapper's pure core, stdlib only), `check-rust` (fmt, clippy, unit
  tests — a first build needs network and git access to the private khlenv
  repo), plus a CMake build of the C library and its ctest unit tests.
  Every gate covers pure code only (no Redis, no network) — with one named
  narrowing: `test_feed` swaps `kdash_feed.c`'s Redis calls for a fake so the
  counted readers' `-1` contract is exercised rather than asserted (CD-10 as
  amended in sprint 016). The socket paths themselves are verified live with
  `just dump` and `just pub-check`, which need `REDISCLI_AUTH` or the CD-12
  env file. Prefer `pub-check` to `pub-endpoint` for "can this host publish":
  `endpoint` issues no command and so cannot tell a working auth route from
  no credential at all (CD-25).
