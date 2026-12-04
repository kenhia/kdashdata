# Sprint 031 — a Codex session feed (`codex:session:*`)

Proposal korg:5058, covering WI 5054. Outside program korg:4951, watched by
the same overseer. Branch `031-codex-session-feed`. Run as karc leg
`kdashdata-07e588` on kai.

The brief splits the sprint at a question. Turn 1 investigates, drafts the
contract here, and asks Ken two things: what "activity" honestly is for a
Codex session, and which program writes the record. Nothing outside kdashdata
is written and nothing is installed on any host until he answers.

## Premise check

WI 5054's premises hold. No `codex:session` key, schema or registry row
existed; `codex:limits` (CD-33) is the only Codex contract. kctrldeck's merge
reads `claude:session:*` and `ghcp:session:*` (per the WI; kctrldeck is not
cloned on kai, so the line was not re-read). The `codex` namespace is already
in both publisher allowlists, so the new key needs no allowlist change. No
guiding plan lists kdashdata.

One premise drifted in the useful direction. The WI says the Codex hook "only
knows turn start and turn end plus its reply footer". That is what ksitrep's
hook *declares*, not what Codex *offers*: codex-cli 0.173.0 declares
`PreToolUse`, `PostToolUse`, `PermissionRequest`, `SubagentStart`,
`SubagentStop`, `PreCompact` and `PostCompact` besides the four ksitrep uses.

## What was measured

A scratch `CODEX_HOME` under `.scratch/` with every declared event wired to a
stdin dump, run as `codex exec --dangerously-bypass-hook-trust --enable hooks`
on kai, codex-cli 0.173.0. The home had no credentials, so the model call
failed with a 401. That made the probe safe, since nothing was installed or
authenticated, and it limited the probe to the events that fire before a
model replies.

- `SessionStart`: `session_id`, `transcript_path`, `cwd`, `model`
  (`gpt-6.2-sol`), `permission_mode`, `source` (`startup`).
- `UserPromptSubmit`: the same, plus `turn_id` and `prompt`.
- `SessionEnd`: `session_id`, `transcript_path`, `cwd`, `reason`.
- No event carries a timestamp or a title.
- `session_id` is a UUIDv7. Its millisecond prefix ÷ 1000 gave 1796350474,
  the same second the rollout file was created.
- `Stop` did not fire (no turn completed). ksitrep measured it on 0.171.0:
  it carries `turn_id` and `last_assistant_message`.
- `PermissionRequest` is declared but unobserved. It needs an authenticated
  turn that asks for approval.

## Decisions (CD-34)

- `claude:session`'s field set again: CD-21 applied a second time.
- `working` ← `UserPromptSubmit`; `awaiting` ← `Stop` on a root turn, and
  `SessionStart`; `ts` refreshed by `PreToolUse`/`PostToolUse`; DEL on
  `SessionEnd`. `blocked` stays in the enum, unwritten until
  `PermissionRequest` is seen live.
- `title` absent; `model` verbatim; `started_ts` from the UUIDv7; `ts` from
  the publisher's clock, bounded at 1e11 like every new family's.
- The writer reaches `rpi53:6379` through `KDASH_CLAUDE_REDIS`, as
  `ghcp-pub.sh` does, so all three session families are read on one handle.

The schema carries three examples and five counterexamples (a millisecond
`ts`, a millisecond `started_ts`, a reader-derived `idle`, a missing `ts`, a
string `ts`). The Python wrapper's key test now includes a UUIDv7 session key.

## The writer

Three candidates.

1. **ksitrep's Codex hook also writes Redis** (spawning `kdash-pub`). It
   changes no `hooks.json`, and on cleo a changed script under the same path
   keeps Ken's `/hooks` trust. Against: it declares only four events, so no
   heartbeat (a turn longer than 15 min greys to idle) and no `blocked`, and
   adding them changes `hooks.json` anyway. Its `SessionEnd` worst case is
   already ~2.9 s of Codex's 3 s clamp, so a synchronous DEL does not fit and
   the row would ghost for the 2 h TTL. And it would make ksitrep, the SITREP
   daemon's repo, the owner of a dashboard feed whose siblings both live in
   kdeskdash.
2. **A `hook` mode in kdeskdash's `codex-pub.sh`**, beside its `poll` mode,
   mirroring `claude-pub.sh`'s hook mode and `ghcp-pub.sh`. It runs as its own
   command per event, with its own 3 s budget for the DEL, plus the
   heartbeat and permission events. Against: `~/.codex/hooks.json` is one file
   that ksitrep's recipe writes whole and refuses to merge into, and
   `codex-trust.cjs` trusts only `ksitrep-hook.cjs` commands. So k-homelab has
   to compose the file from both owners and seed trust for both. On cleo,
   Ken edits the file by hand and re-approves in `/hooks`, because editing it
   voids the trust he gave.
3. **A timer poller reading rollouts.** It sees no events, so it can only
   infer liveness from file mtimes, lags by the timer period, and cannot DEL
   promptly. Rejected.

**Recommended: 2.** It is the family's existing shape, it is the only option
that fits the `SessionEnd` budget, and it is the only one where `awaiting` and
`blocked` cost nothing extra.


## Ken's answer (turn 2)

On 2026-12-03 Ken said "Take both" (korg:5058 comment 5292, relayed by the
overseer). The activity set is as drafted, and the writer is option 2,
kdeskdash's `codex-pub.sh hook`. CD-34 records both rulings and the registry
row is now **v1**, naming that writer as "not yet built". The overseer opens
the kdeskdash hook mode, the ksitrep `hooks.json` installer change and the
host installs as separate slices. This repo wrote in none of them and
installed nothing.

WI 5054 stays open: its done-when needs a live record from every Codex host,
and this repo can only land the contract.

**A Rust edit reverted to keep the ship from cutting a release.** Turn 1 also
updated the Rust allowlist's comment (`codex` "is the usage limits
exception") and added a UUIDv7 session key to its key test. `publishers/rust/src`
is one of `just version`'s inputs, so that edit would have moved `kdash-pub`
from `0.1.0-6381ec3` to a new version. `just publish` would then have cut a
release and `just deploy` installed it on every host, for a comment. Reverted.
The Rust comment still says "usage limits"; the next sprint that changes
`publishers/rust/src` for a real reason should widen it to sessions (CD-34).
The Python comment and test, which `just version` does not read, kept their
update. Rust's allowlist accepts any `codex:` key, so behaviour is the same.

## Deployed

2026-12-03 19:01 PST, from the karc ship turn of leg `kdashdata-07e588` on kai, after PR #32
squash-merged as `6a5cd48`.

- **`just publish` was a no-op:** it printed "nothing to publish:
  0.1.0-6381ec3 already in the store". The squash commit touches none of
  `just version`'s inputs, and `just version` on merged `main` reads
  `0.1.0-6381ec3`.
- **`just deploy` was deliberately skipped**, per the overseer's clearance
  (korg:5058 comment 5296). It would have reinstalled the unchanged
  `kdash-pub 0.1.0-6381ec3` on kai, kubs0 and the other publisher hosts.
  That counts as an install on kai and kubs0, Ken was not asked about it for
  this sprint, and his OK for sprint 030 does not carry over. Nothing here
  changes the binary, so every host stays exactly as it was.
- **Nothing to verify live:** the contract has no writer yet. The first live
  `codex:session` record is the acceptance trigger of the kdeskdash writer
  slice (korg:5158) and the installs that follow it.
