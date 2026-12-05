# Sprint 033 — Optional `waits` on `kdash:agents` bars

Proposal korg:5053 (kpidash), covering kpidash WI 5050, slice 5 of program
korg:5204. This is the contract step of a three-repo change. It runs in the
order kdashdata → ksitrep → kpidash, all in one karc leg (`kpidash-44a821`) on
kai, and this repo's half is on branch `033-cd31-waits`. kpidash sprint 051
holds the narrative for the whole change.

## Goal

A long bar on kpidash's Agents card cannot show that the session sat idle for
hours inside it. The publisher already knows: its working spans have gaps.
This sprint gives the contract somewhere to put them.

## Premise check

- **Holds.** CD-31 v1 has no sub-segments on a bar. The schema's
  `additionalProperties: true` and the provider precedent (sprint 029) make an
  additive optional field the established route.
- **Coordination with korg:4950 holds.** It shipped as sprints 029 and 030,
  and this sprint builds on its `provider` field.
- No guiding plan lists kdashdata.

## Decisions

- **The shape is `waits: [[start, end], …]`,** as WI 5050 proposed: pairs, not
  objects, because the stamps are the whole of a wait.
- **Rules:** at least 30 min (`KDASH_AGENTS_WAIT_MIN_S` 1800), inside the bar,
  sorted and non-overlapping, at most 8 per bar (`KDASH_AGENTS_WAITS_MAX`),
  newest kept. Ken's 30-min decision is in a comment on WI 5050, and 60 min is
  pre-approved. Either value satisfies the reader's floor.
- **The reader skips a bad pair, never the bar.** Each pair is judged alone,
  and a skipped one is counted in `waits_skipped`. A `waits` that is not an
  array counts once. Past 8 the oldest kept pair is evicted and
  `waits_truncated` is set. That is the same eviction rule as for bars.
- **VALUE_MAX went from 64 KB to 128 KB.** The full-cap record grew from about
  55 KB to about 85 KB once every bar carries 8 full-precision waits. The
  full-cap test in `test_feed.c` now carries them and asserts more than 64 KB.
- **`kdash_agents_t` grew from about 21 KB to about 34 KB** (34,608 bytes on
  x86_64), and the size notes say so.
- **`jsonschema_mini` learned `minItems`.** The pair's item schema needs it
  ("exactly two"), and the validator refuses any keyword it does not
  implement, so it was added there rather than spelled some other way.

## What shipped

- `contracts/schemas/kdash-agents.schema.json`: `waits` on the bar, an example
  bar that carries one, and three counterexamples (a three-number pair, an
  object pair, and nine waits).
- `include/kdash/kdash_payload.h`, `src/kdash_payload.c`:
  `kdash_agent_wait_t`, `waits` / `waits_count` on the bar, and
  `waits_skipped` / `waits_truncated` on the record.
- `src/kdash_feed.c`: VALUE_MAX is now 128 KB. `include/kdash/kdash_feed.h`
  carries the new record size.
- Tests: `test_payload` covers absent, `[]`, the Kwebi night (one bar
  21:00–09:10 with a wait 21:31–08:15), ten kinds of bad pair plus a
  non-array, and ten good pairs where the newest 8 are kept. `test_feed`'s
  full-cap record now carries waits.
- Docs: registry entry, the CD-31 addendum in `docs/architecture.md`, and
  both Status paragraphs.

## Not done here

- **Deploy.** The overseer's brief (korg:5053 comment 5373) holds `just
  deploy` until Ken's OK at the ship. It reinstalls `kdash-pub` and libkdash
  on every deploy target, which is how sprint 030 ran (kai, kubs0, cleo,
  komarchy, kbook2, thrall). This change touches no publisher code, so the
  `kdash-pub` binary is unchanged in behaviour.

## Deployed

kdashdata#34 was squash-merged as `4385a7f` on 2026-12-05, on the karc ship
turn of kpidash leg kpidash-44a821, under the overseer's clearance (korg:5053
comment 5388). kai's checkout was pulled to `main`.

Publish and deploy were skipped on the overseer's ruling. `just version`
reads `0.1.0-6381ec3` both before and after, because `publishers/rust/**` is
unchanged, so a deploy would reinstall the same `kdash-pub`.

kpidash pins `lib/kdashdata` to `4385a7f` (kpidash `244aa92`), and it is
live on rpi53 as kpidash `b55c945`. ksitrep 012 (`0.1.0-ae17038`) is the
writer, installed on kai.
