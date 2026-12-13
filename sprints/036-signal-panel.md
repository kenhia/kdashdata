# Sprint 036 — `kdash:signal:panel`: the-signal's panel, contracted and parsed (CD-35)

Proposal korg:5406, covering kdashdata WI 5402, in program korg:5409
(the-signal on rpidash). Run as karc leg `kdashdata-11fb94` on kai, branch
`036-signal-panel`. kpidash WI 5405 (the lamp panel that draws it) waits on
this.

## Goal

the-signal's server started writing `kdash:signal:panel` on central on
2026-12-13 (the-signal sprint 004, korg:5390), ahead of any contract, so the
key was off-contract. This sprint accepts its shape as v1: finished words
plus a drawable `scene`. Ken ruled before the sprint started that libkdash
parses the scene (proposal comment 5609), which made it an M, not an S.

## Premise check

- **Draft schema: holds.** Copied unchanged from the-signal's `main`; it
  passes `jsonschema_mini.check_schema_file` with 3 examples and 6
  counterexamples, and needs no new validator keyword.
- **Live record: holds.** `kdash-pub get kdash:signal:panel` from kai
  returned a 2,279-byte record that validates against the schema.
- **`VALUE_MAX`: holds.** 131072 is far above the 16 KB limit; unchanged.
- **Item 4, "teach both allowlists the `kdash:signal` family": gone.** The
  allowlists are per namespace (the first segment), and `kdash:signal:panel`
  is in the `kdash` namespace, which both already list. `check-docs` agrees:
  the registry's families still match both allowlists with no change.
- No guiding plan lists kdashdata.

## Decisions

Taken before the sprint and not reopened: the parser lives in libkdash.

Left to the leg, and recorded in CD-35:

- **Storage: fixed pools sized by the 16 KB record limit**, rather than every
  cap as a fixed array (over 1 MB), a caller-supplied arena (every caller
  sizes a buffer for a bound the contract already fixes), or a visitor
  callback (draws before the record is checked whole). The parser enforces
  the byte limit, which bounds the numbers (≥ 2 bytes of JSON each) and the
  text, so a layer and a primitive are `[first, count)` ranges into pools.
  **`sizeof(kdash_signal_panel_t)` = 90,312 bytes** on x86_64 and on aarch64
  (`aarch64-linux-gnu-gcc`, `nm -S`). The densest record that fits 16 KB —
  7,168 numbers in 16,162 bytes — fits the 8,192-number pool, and
  test_payload builds it.
- **Rejection stops at `scene.layers`.** A bad top-level field rejects the
  record. A malformed layer or primitive is skipped and counted; past a cap
  the first are kept and flagged. So the schema's "one-number `p`" and
  "33 layers" counterexamples still leave a drawable record in C — the
  validator rejects the record, and the reader draws what it can, as every
  other counted reader here does.
- **The two writer obligations are guarded, not trusted.** `gauge.at` above
  `gauge.of` is clamped (`gauge_clamped`); an odd-length `p` is skipped.
- **Strings over their bound reject**, they are not truncated, like
  `req_name`; bounds count characters, buffers hold 4 bytes per character.
- **Colours are lower case only**, as the schema's pattern says.

## What shipped

- `contracts/schemas/kdash-signal-panel.schema.json` — the-signal's draft,
  unchanged.
- `contracts/registry.md` — a row in the kdash family table and a section,
  which keeps it apart from `kdash:panel:{host}` (a control command).
- `docs/architecture.md` — **CD-35**: a record may carry drawing primitives;
  the three rulings (libkdash parses, fixed pools, rejection stops at the
  layers) and the measured size.
- libkdash: `kdash_parse_signal_panel()`, `kdash_signal_points()`,
  `kdash_signal_text()` and `kdash_signal_panel_t` in `kdash_payload.h`;
  `kdash_signal_panel()` in `kdash_feed.h`; `KDASH_KEY_SIGNAL_PANEL` in
  `kdash_keys.h`; `kdash_dump` prints the panel and its scene's shape.
- Tests: `test_payload` parses **every `examples` entry straight from the
  schema file** (a new example is a new test case; `KDASH_SCHEMA_DIR` is a
  compile definition), then every head rejection, every skip rule, the caps,
  the dense-record pool bound and the 16,384/16,385-byte edge. `test_feed`
  covers OK / UNAVAIL / ABSENT, the key, and a padded 16 KB+ record reading
  ABSENT.

Negative-tested: removing the odd-length check failed two tests, and removing
the 16 KB check failed one; both restored.

## Verification

- `just check` green.
- Live, from kai with `/etc/khomelab/secrets.env` sourced: `kdash_dump`
  printed the live record through the new reader — "The String", gauge 11.16
  of 15, an `ai` log line, scene `string` at 500 ms with one layer of 10
  texts, nothing skipped.

## Cross-repo changes made

- **the-signal `82aebe1` and `ed1eb5a`** on `main`, pushed, and `git
  status -sb` reads `## main...origin/main` with nothing modified:
  `82aebe1` deleted `docs/kdash-signal-panel.schema.json`, and `ed1eb5a`
  pointed `docs/panel.md`'s contract row at this repo's copy (see Repaired
  in passing for why it took two commits). Ken's ruling required it in this session.
  the-signal's `just check` was green, and the commit went straight to `main`
  as `[skip ci]`, which is how that repo lands docs. The link resolves once
  this sprint merges.

## Repaired in passing

Both found by the overseer's pre-ship review (korg:5406 comment 5617).

- **the-signal's link edit never landed.** `82aebe1` held only the
  deletion: `git rm` staged it, and the `docs/panel.md` edit was left
  unstaged, so the-signal's `main` named a file that no longer existed and
  the clone was dirty. Committed and pushed as `ed1eb5a`; `status -sb` is
  clean and level with origin.
- **Scene numbers past float range.** `sig_num` and `sig_points` accepted
  any finite double and cast it to `float`, which is undefined past
  `FLT_MAX` (in practice infinity at the renderer). Only `w` (1..8), `at`
  (0..1) and `gauge.of` (≤ 100) have a schema maximum. Every other scene
  number (`p`, `x`, `y`, `vx`, `spin`, `wrap`, `blink`, `pitch`, `r`) is now
  refused past `FLT_MAX`, and its primitive or layer is skipped and counted.
  `gauge.at` (no schema maximum) no longer goes through a float at all: it
  stays a double and is clamped to `of`. test_payload covers 1e300 in a
  line, a ring, a text's pitch, a layer's wrap and a gauge, and 3.4e38 kept.
  Removing the bound failed that test.

## Not done here

- kpidash's lamp panel (WI 5405) is the reader, and it pins `lib/kdashdata`
  to this sprint's merge commit.

## Deployed

kdashdata#37 was squash-merged as **`2e7e502`** on 2026-12-13, on the karc
ship turn of leg `kdashdata-11fb94`, under the overseer's clearance
(korg:5406 comment 5620). kai's checkout was pulled to `main`. **`2e7e502` is
the libkdash release that carries the parser**: kpidash 054 (korg:5408) pins
`lib/kdashdata` to it, and WI 5402 names it.

`.sprint-deploy`'s `recipe: publish` ran and no-op'd: "nothing to publish:
0.1.0-6381ec3 already in the store", because `publishers/rust/**` is
unchanged. `recipe: deploy` was dry-run (`just deploy --dry-run`). It
resolved to that same `0.1.0-6381ec3` for kai, kubs0, cleo, komarchy, kimac
and thrall (kbook2 and thrall-arch did not answer, which is allowed). So the
real run was skipped, as in sprints 033–035: it would have reinstalled the
identical binary. The library ships to consumers by pin, not by deploy.
Live behaviour was already verified on the branch: `kdash_dump` read the
live `kdash:signal:panel` through `kdash_signal_panel()`.
