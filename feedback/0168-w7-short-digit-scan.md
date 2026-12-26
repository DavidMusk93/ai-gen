---
id: "0168"
title: "Wave 7: bounded short-digit SWAR parsing for raw scans and lazy decode"
status: done
priority: P0
area: [fullchain, raw-scan, lazy-decode, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Replace scalar digit loops for short ASCII integers and two-fraction decimals in eager raw tile storage and selected lazy decode with bounded 8-byte SWAR parsing; keep signs, wider fields and malformed inputs on out-of-line scalar fallbacks."
compat: "Extends the raw tile reader with mapped byte length on returned tiles and bounded wide loads; exact grammar, error messages, selectors, lazy masks, fair receipts and policy inputs are unchanged."
---

# Wave 7: bounded short-digit SWAR parsing for raw scans and lazy decode

## Summary

- Added `raw_parse_short_digits` and `raw_parse_dec2_fast` in
  `src/aigen_raw.c`: 1..8 ASCII digits are loaded from the mapped file with
  an 8-byte read guarded by the file length, masked to the field, validated
  byte-wise, left-padded and evaluated with two 16-bit SWAR multiply-add
  stages; fixed two-fraction positive decimals reuse the same whole-digit
  parser and validate the two fraction digits directly.
- Eager tile stores (`raw_store_field`) and selected lazy decode
  (`aigen_raw_tile_decode_selected`) take the SWAR path for I32, I64 and DEC2;
  `aigen_raw_tile` now carries mapped byte length so decode bounds the wide
  load safely. Rare signed, wider, malformed and near-EOF fields call
  out-of-line scalar fallbacks that preserve the original exact grammar and
  error text.
- Paired SF2 profile A/B medians against the Wave 6 binary drop execution
  time on numeric-heavy scans while compile time stays unchanged: q8
  `883.4 -> 711.6 ms`, q9 `1195.8 -> 1027.7 ms`, q5
  `761.9 -> 651.3 ms`, q17 `661.7 -> 573.9 ms`, q21
  `925.8 -> 850.5 ms`, q7 `972.7 -> 897.7 ms`, q18
  `518.1 -> 462.1 ms`, q3 `692.8 -> 668.6 ms`, q10
  `499.6 -> 481.1 ms`, q20 `426.8 -> 409.5 ms`, q13
  `171.0 -> 155.7 ms`, q6 `380.9 -> 368.5 ms`, q11
  `76.8 -> 66.2 ms`, q2 `62.9 -> 58.6 ms`; paired SF2 execution totals
  drop `11539.0 -> 10737.0 ms` (-802 ms, -7.0%). Compile medians remain
  neutral. Date/string/lazy scans without many short numeric fields show
  small mixed layout sensitivity (q1 `821.7 -> 835.3`, q12
  `681.7 -> 693.6`, q14 `313.6 -> 324.1`, q19 `479.0 -> 489.9 ms`).
- Rejected after paired measurement: applying the same SWAR fast paths inside
  `raw_filter_keep` for the admitted raw-predicate scan regressed the filtered
  q6 path by about 2.7 ms relative to the simpler store/decode scope; that
  filter evaluator stays on its scalar parser.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.143050-0.376242` of DuckDB time (2.66x-6.99x faster); all `<= 0.50`.
  Previous range was `0.138594-0.376159`.
- Worst is q16 SF1 at `0.376242` (was `0.376159`), q16 SF2
  `0.353568` (was `0.371444`); q1 SF1/SF2 `0.212519` / `0.212856`;
  q2 `0.319868` / `0.244517`; q3 `0.238280` / `0.239640`; q5
  `0.259650` / `0.251036`; q6 `0.168316` / `0.161426`; q7
  `0.296508` / `0.302390`; q8 `0.237954` / `0.232859`; q9
  `0.261063` / `0.260347`; q10 `0.191964` / `0.184882`; q11
  `0.328217` / `0.268996`; q13 `0.197764` / `0.177241`; q17
  `0.299878` / `0.299193`; q18 `0.181163` / `0.172349`; q19
  `0.162098` / `0.156988`; q20 `0.181544` / `0.172522`; q21
  `0.301227` / `0.290146`; q22 `0.255350` / `0.221534`; fastest q15
  SF2 `0.143050`.
- SF2 profile suite 22 cases, 0 failures; single-run profile compile totals
  `359.1 -> 366.8 ms` (A/B compile medians unchanged), execute range
  `30-1024 ms`.
- Receipts and profile are bound to source digest
  `d8a616c51ded6353bc7892868f741ea5f40230baba208b9d1d8f615d750c5586` and
  binary SHA-256
  `ea44db9b190d189665071e9288668bc2958cf02013897cd1391b7e0b33f95d28`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New unit coverage in `tests/test_raw.c`: 1..8 digit integers and decimals,
  leading zeros, signed/wider fallbacks, lazy dense/sparse decode through the
  SWAR paths, and near-EOF fallback parsing.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                               |
| -------------------------------------------------------------------- | ------------------------------------------------------------------ |
| `include/aigen_raw.h`                                                | Carry mapped source length on raw tiles for bounded wide loads     |
| `src/aigen_raw.c`                                                    | Bounded SWAR short-digit scan and decode paths plus slow fallbacks |
| `src/aigen_rel_lane.c`                                               | Propagate tile byte length on raw candidate tiles                  |
| `tests/test_raw.c`                                                   | Short-digit scan, lazy decode and fallback unit coverage           |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Raw scan parse rows, closure matrix and receipts                   |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths              |
