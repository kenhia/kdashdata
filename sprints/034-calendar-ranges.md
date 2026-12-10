# Sprint 034 — Optional `ranges` on `kdash:calendar` (CD-30 addendum)

Proposal korg:5243, covering kdashdata WI 5240, slice 1 of program korg:5246
(the vacation-range border on the calendar card). Run as karc leg
`kdashdata-c85005` on kai, branch `034-calendar-ranges`. korg's publisher
(korg:5244) and kpidash's card (korg:5245) both wait on this.

## Goal

Ken wants one continuous border around a vacation (the program's first
range) on kpidash's time and calendar card, and declined tagging those days
as single days off (2026-12-09). The feed has nowhere to say "this run of
dates is one thing". This sprint gives it a place.

## Premise check

- **Holds.** CD-30 v1 has no range concept; the schema's top level is
  `additionalProperties: true`, so an optional field is additive, as the
  CD-31 `provider` and `waits` addenda were. `kdash_calendar_t` had no range
  fields, and the C reader ignored unknown top-level fields.
- No guiding plan lists kdashdata.

## Decisions

Taken by the overseer and not reopened: addendum not v2; ranges carry true
dates and the publisher lists every range overlapping `[from, to]`; ranges
are independent of `days`.

Left to the leg:

- **Unknown kind: skip and count** (the WI's lean). `kind` is a closed enum
  in the schema, so a new kind is a contract amendment, and a reader built
  before it counts the range in `ranges_skipped`. A neutral outline would
  draw something nobody specified.
- **Overlap is allowed,** each range drawn on its own. Forbidding it would be
  an obligation the validator cannot check, and buys the card nothing.
- **Cap 16, first kept,** as `days` keeps its earliest.
- **A range must touch the window,** or it is skipped and counted, like a day
  outside it. An inverted or malformed range is skipped too. Nothing about
  `ranges` ever rejects the record; a non-array `ranges` (null included)
  counts once, as `waits` does.
- **Helper signature:** `kdash_calendar_range(cal, date, after)` returns the
  next range containing `date` — NULL for the first, the previous result for
  the next — so overlap is visible rather than hidden behind first-wins. Not
  gated on the window: a hit outside it is true (true dates), a miss there is
  unknown. An `after` that is not one of `cal`'s own slots returns NULL.
  `kdash_calendar_range_kind_from_str()` / `_str()` map the words.

## What shipped

- `contracts/schemas/kdash-calendar.schema.json`: `ranges` with item schema;
  the November example carries a vacation range, a new example whose window
  starts inside it carries it starting before `from` (plus a range running past `to`), one with
  `ranges: []`; six counterexamples (missing `kind`, null `label`, locale
  date, unknown kind, object instead of array, 17 ranges).
- `include/kdash/kdash_payload.h`, `src/kdash_payload.c`:
  `kdash_calendar_range_t`, the kind enum, `ranges` / `ranges_count` /
  `ranges_skipped` / `ranges_truncated` on `kdash_calendar_t`, the parser,
  the walker and the kind mappers.
- **`sizeof(kdash_calendar_t)` is 22,464 bytes** on x86_64, and the same on
  aarch64 (a `_Static_assert` compiled with `aarch64-linux-gnu-gcc`); it was
  19,960. kpidash holds it statically, so the card slice needs this number.
- Tests: `test_payload` covers absent and `[]`, today's publisher's record
  (no `ranges`), a view whose range starts the month before `from`, a view with
  the independence-from-`off` check, overlap walked through the helper,
  twelve kinds of bad range, a non-array and a null `ranges`, a 31-character
  UTF-8 label, the 16 cap, NULL and foreign-`after` safety, and the kind
  words. `test_feed`'s full-cap calendar now carries 16 ranges with 31 astral
  `\u`-escaped label characters each: about 16.5 KB, under `VALUE_MAX`.
- `examples/kdash_dump.c` prints the ranges and marks the one holding today.
- Docs: the registry entry, the CD-30 addendum in `docs/architecture.md`, and
  both Status paragraphs.

Negative tests: replacing the window-overlap check with `return true` failed
`test_payload`; dropping `kind` from the item's `required` failed
`check-docs` on the missing-`kind` counterexample.

## Not done here

- **Deploy.** No publisher code changed (`publishers/**` untouched), so
  `kdash-pub` is unchanged; the library reaches kpidash through its
  `lib/kdashdata` pin, which the card slice (korg:5245) moves.

## Deployed

kdashdata#35 was squash-merged as `32f674a` on 2026-12-10, on the karc ship
turn of leg `kdashdata-c85005`, under the overseer's clearance (korg:5243
comment 5441). kai's checkout was pulled to `main`.

`.sprint-deploy`'s `publish` and `deploy` were skipped on that clearance ("there
is nothing to deploy, because no publisher changed"), as in sprint 033.
`just version` reads `0.1.0-6381ec3` before and after, because
`publishers/rust/**` is unchanged, so publish would have no-op'd and a deploy
would reinstall the same `kdash-pub`. The library reaches kpidash through its
`lib/kdashdata` pin, which korg:5245 moves to `32f674a`.
