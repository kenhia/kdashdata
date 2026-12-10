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

## Not done

- **Git history** still holds the old text. Rewriting it is Ken's call, raised
  by the overseer.
- **Sprint 025's fixtures** break the same rule (real 2026-11-25 / 11-27 tags
  and "Ken's birthday"). Outside this proposal's stated scope; raised for a
  ruling on korg:5253 rather than folded in.
