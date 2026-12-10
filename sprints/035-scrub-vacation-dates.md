# Sprint 035 — Scrub personal dates from the CD-30 ranges addendum

Proposal korg:5253, an overseer finding inserted into program korg:5246 after
reviewing sprint 034 (`32f674a`). Run as karc leg `kdashdata-c667bb` on kai,
branch `035-scrub-vacation-dates`. Covers no work items.

## Goal

kdashdata is public. Sprint 034 wrote the program's first range — a real
vacation, with its real dates — into the schema description and examples, the
registry and architecture text, both orientation files, `kdash_payload.h`, the
tests and its own sprint record. The house rule (korg WI 4664) is that personal
names and dates stay in korg's database and fixtures use made-up ones. This
sprint replaces them. No field name or behaviour changes.

## What changed

- **Wording.** "a vacation" wherever the text named whose; the architecture
  and sprint 034 record no longer say when.
- **Dates.** Every range that carried the real dates now uses the made-up
  2027-01-27..2027-02-05, which still crosses a month boundary.
  - Schema: the November example carries it inside the window; the second
    example became **February's view** (`from` 2027-02-01, `to` 2027-05-01,
    `ts` 1801468800, Valentine's Day and Presidents' Day as its days), so the
    range still starts before `from`; the five ranges counterexamples moved
    to the same window, and the 17-range counterexample's ends moved into it
    too.
  - `tests/test_payload.c`: the before-`from` test is February's view of the
    made-up range (first day 01-27 before `from`, last day 02-05 inclusive,
    01-26 and 02-06 outside); the independence test is January's view with
    the 28th in the range and untagged; the overlap test's one-day range moved
    to 02-01; the bad-range, non-array and label tests use the made-up pair.
  - The full-cap records (`test_payload`'s 20-range over-cap, `test_feed`'s
    16-range calendar) never carried the real dates and are unchanged.
- The registry's true-dates example now reads "on 2027-02-01 a range that
  began on 2027-01-27 still reads `2027-01-27..2027-02-05`".

## Verification

`just check` green (all four gates). Negative test: moving the "day after the
range" check from 02-06 to 02-05 fails `test_payload` at the expected line,
so the rewritten range assertions are exercised, not vacuous. A grep for the
real dates, their locale form and the old phrasing finds nothing outside
`.git`.

## Repaired in passing

The overseer ruled it a repair (korg:5253): sprint 025's fixtures broke the
same rule, with real days off and a real birthday's date under a personal
label.

- **Schema** (`kdash-calendar.schema.json`): the November example's two
  personal days are gone; the run of three days off now sits around MLK Day
  — 2027-01-18 (holiday, now `off: true`), 2027-01-19 bare, 2027-01-20 day
  off and `Sam's birthday` in one entry. The `special` description's example
  name is `Sam's birthday`.
- **`tests/test_payload.c`**: the same run replaces the old one in the
  first calendar test; the bare-day-off check moved from `days[1]` to
  `days[2]`, and the two-tags check reads the 20th. The all-three-tags
  comment no longer names whose day off it is.
- **`tests/test_feed.c`**: `CALENDAR_JSON`'s one day is 2027-01-20,
  `Sam's birthday`.
- **`sprints/025-calendar-feed-contract.md`**: the test summary no longer
  ties a date to the birthday.

Every case is kept: a worked holiday, a bare day off, a holiday taken off,
one entry with a day off and a special, all inside the same window. Negative
tests: pointing the bare-day check back at `days[1]` and changing the
expected birthday name both fail `test_payload` (lines 1600 and 1606);
moving `CALENDAR_JSON`'s day outside the window fails `test_feed` at 471.
All restored; `just check` green.

A grep for `Ken` beside a date found the rest are decision dates in work
records ("Ken ruled on 2026-09-22"), not personal days, and were left alone.

## Not done

- **Git history** still holds the old text. Rewriting it is Ken's call, raised
  by the overseer.

## Deployed

kdashdata#36 was squash-merged as `45d5cbe` on 2026-12-10, on the karc ship
turn of leg `kdashdata-c667bb`, under the overseer's clearance (korg:5253
comment 5450, "Nothing needs deploying"). kai's checkout was pulled to `main`.

`.sprint-deploy`'s `recipe: publish` ran and no-op'd: "nothing to publish:
0.1.0-6381ec3 already in the store", because `publishers/rust/**` is
unchanged. `recipe: deploy` was skipped on the clearance, as in sprints
033 and 034: it would reinstall the same `kdash-pub`. No library behaviour
changed, so no consumer pin needs to move. Per the clearance, korg:5244
should vendor the schema from `45d5cbe` or later, not from `32f674a`.
