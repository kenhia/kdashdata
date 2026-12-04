# Sprint 032 — CD-34 catches up with the built writer

Proposal korg:5166, no covered work item: a repair the overseer opened after
kdeskdash sprint 051 (korg:5158) built the `codex:session` writer and
relayed the contract text it could not write itself (handoff korg:5164).
Branch `032-cd34-writer-live`. Run as karc leg `kdashdata-b3ab06` on kai.
Docs and schema text only.

## Premise check

- The schema's `status` description still said `blocked` was unobserved, and
  the registry row and section still said "not yet built". Both claims this
  sprint corrects were present. **Holds.**
- **Drifted, on timing:** kdeskdash `origin/main` was still at publisher
  `VERSION` 2.7.1 when this started. Sprint 051 was cleared to ship
  (korg:5158 comment 5304) but had not merged. The text says "since kdeskdash
  publisher 2.8.0" as the proposal asks; it becomes true when 051's
  `publish-publisher` runs, which the clearance already ordered.
- No guiding plan lists kdashdata.

## What changed

- `contracts/schemas/codex-session.schema.json` — `status.description`: the
  sentence from "`blocked` has a candidate source" through "until the
  freshness ladder ages it." is replaced with 051's measured wording, used
  verbatim. No keyword, enum, example or bound changed, so this is still v1.
- `contracts/registry.md` — the family table's row names the writer "since
  kdeskdash publisher 2.8.0 (installed on no host yet)". In the section,
  the status line is reworded the same way, the `blocked` source row now
  gives what was measured, and a paragraph records that a subagent shares its
  parent's `session_id`, which is why the root-turn filter matters.
- `docs/architecture.md` — CD-34 gains "Amended, sprint 032". It records
  the refinement that the approved command's `PostToolUse` writes `working`,
  the one tool event that changes `status`. The overseer accepted it on
  review (korg:5158 comment 5304), and Ken was told. The amendment also
  records the denial behaviour, the shared `session_id`, and that the writer
  is installed on no host yet.
- `CLAUDE.md` and `.github/copilot-instructions.md` — the Status line.

## Not touched

`publishers/rust/src` and every other `just version` input, so `kdash-pub`
does not move off `0.1.0-6381ec3` and `just publish` is a no-op.
WI 5054 stays open: its live read is the acceptance after the host installs.

The timing drift closed before the ship: kdeskdash 051 merged and published
publisher `2.8.0-70e4e24` (PR #61, `70e4e24`; korg:5158 comment 5308), so
"since kdeskdash publisher 2.8.0" was true when this merged.

## Deployed

2026-12-03 19:50 PST, from the karc ship turn of leg `kdashdata-b3ab06` on
kai, after PR #33 squash-merged as `4daed63`. Cleared by the overseer in
korg:5166 comment 5310.

- **`just publish` was a no-op:** it printed "nothing to publish:
  0.1.0-6381ec3 already in the store". No `just version` input changed.
- **`just deploy` was deliberately skipped**, per the clearance. It would
  have reinstalled the unchanged `kdash-pub 0.1.0-6381ec3` on kai, kubs0 and
  the other publisher hosts, and Ken was not asked. Every host stays as it was.
- **Nothing to verify live:** this ship changes contract text only. The
  writer is installed on no host yet, so the first live `codex:session` record
  remains WI 5054's acceptance after the host installs.
