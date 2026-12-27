---
id: "0174"
title: "Wave 13: SSE2 digit/date parsing and localized raw scan state"
status: done
priority: P0
area: [fullchain, raw-scan, simd, host-kernel, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Validate and convert 1..8 digit integers and 4..8 byte DEC2 fields in one SSE2 pass, parse ten-byte dates with SWAR multiply-add stages, and keep raw tile/open scan hot state in local registers across aliased column stores."
compat: "Exact raw grammar is preserved; signs, wider fields, malformed inputs and near-EOF loads keep scalar fallbacks, and tile/open reader state, lazy/compact/filter semantics, receipts and policy facts are unchanged."
---

# Wave 13: SSE2 digit/date parsing and localized raw scan state

## Summary

- Perf annotation of the Wave 12 binary showed raw scan still dominated SF2
  execute time. A schema microbenchmark split q1 lineitem parsing (616.8 ms)
  into delimiter-loop overhead (`232.8 ms`), DEC2 fields (`~72 ms` each),
  date (`~82 ms`) and string slices (`~13 ms` each). The tile loop reloaded
  `reader->mask`/`cursor`/`total_rows` after every inlined `void *` column
  store (store-to-load forwarding each delimiter), and DEC2/I32/I64/DATE
  parsers spent 61-95 instructions per field.
- Added `raw_convert_digits8` in `src/aigen_raw.c`: eight left-aligned ASCII
  digit bytes are range-validated with one SSE2 `psubb`/`pminub`/`pcmpeqb`
  compare and converted with three dependent `pmaddwd` stages; non-SSE2
  hosts keep the scalar SWAR polynomial. `raw_parse_short_digits` aligns and
  zero-pads one word before calling it.
- `raw_parse_dec2_fast` removes the dot from 4..8 byte fields, folds whole
  and fraction digits into one aligned eight-digit word and converts once;
  longer whole/fraction fields keep the previous SWAR path and all rare
  signed, wide or malformed forms keep the exact scalar parser.
- Added `raw_parse_date_fast`: one eight-digit SWAR validation over
  `YYYYMMDD`, paired multiply-add extraction for year and month/day, and the
  existing civil-day table with the general `days_from_civil` fallback for
  years outside 1900..2100. It is used by eager stores, filtered scans and
  lazy decode.
- Hoisted tile/open scan hot state (`mask`, `chunk_start`, `cursor`,
  `field_start`, `total_rows`, `row_offsets`, `tile_rows`, filter function
  and context) into locals across the fill loop, syncing only at tile
  yield, EOF and error paths; `raw_store_field` now receives `base`/`bytes`
  explicitly so table bounds do not reload per field.
- Paired SF2 profile A/B against Wave 12 on core 37: compile totals stay
  flat `320.0 -> 319.8 ms`
  (`-0.08%`), and execution totals drop
  `10233.2 -> 9335.4 ms`
  (`-897.9 ms`, `-8.77%`). All 22 queries improve, led by q8
  `671.8 -> 587.8 ms` (`-12.50%`), q3
  `644.3 -> 569.7 ms` (`-11.59%`), q9
  `1007.7 -> 897.0 ms` (`-10.98%`), q5
  `627.1 -> 560.1 ms` (`-10.68%`) and q1
  `822.8 -> 742.4 ms` (`-9.77%`).
- Scan nodes account for most of the win: q9 scan7 `585.9 -> 494.3 ms`
  (`-91.7 ms`), q1 scan0 `611.0 -> 530.5 ms` (`-80.4 ms`), q8 scan11
  `473.6 -> 397.1 ms` (`-76.5 ms`), q3 scan2 `432.2 -> 369.1 ms`
  (`-63.1 ms`), q5 scan10 `403.0 -> 340.6 ms` (`-62.4 ms`), q21 scan3
  `398.8 -> 337.8 ms` (`-61.1 ms`), q12 scan0 `433.3 -> 376.9 ms`
  (`-56.4 ms`), q4 scan1 `325.9 -> 284.8 ms` (`-41.1 ms`), q18 scan2
  `267.2 -> 227.7 ms` (`-39.6 ms`) and q15 scan0
  `238.6 -> 204.0 ms` (`-34.5 ms`).
- Standalone schema microbench confirmed the mechanism: all 7 q1 columns
  `613.2 -> 531.1 ms` (`-13.4%`), skip-only delimiter loop
  `234.4 -> 215.3 ms` (`-8.2%`), q8 mixed I32/DEC2 schema
  `461.8 -> 399.8 ms` (`-13.4%`) and q6 four-column schema
  `433.2 -> 377.8 ms` (`-12.8%`).

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.107601-0.358936` of DuckDB time (`2.79x-9.29x
  faster`); all `<= 0.50`. Previous range was `0.118-0.388`.
- Worst is `q16 SF1` at `0.358936` (was `0.387692`);
  fastest `q14 SF2` at `0.107601`; q1 SF1/SF2
  `0.189942` / `0.191954`; q3 SF1/SF2 `0.203402` / `0.204291`;
  q5 SF1/SF2 `0.225209` / `0.213487`; q8 SF1/SF2
  `0.197014` / `0.193427`; q9 SF1/SF2 `0.227914` / `0.230829`;
  q12 SF1/SF2 `0.170275` / `0.171402`; q15 SF1/SF2
  `0.111561` / `0.108844`; q21 SF1/SF2
  `0.244800` / `0.237146`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `319.8 -> 320.2 ms` (A/B paired
  medians `320.0 -> 319.8 ms`); execute range
  `50-896 ms`; scan node profile totals
  `7187.4 -> 6388.0 ms`.
- Receipts and profile are bound to source digest `66ac70fca6298d77c883d06086fae5ad0e2c83c70c17925ab936a5b016fc7c63` and binary
  SHA-256 `b950c267caebec49333a6c60d4672e7bb7b0c4376443fa91264f01246ff347f3`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New fixtures in `tests/test_raw.c`: date fast-table and slow civil-year
  values, lazy date decode, filtered date scan with global row counts, a
  malformed-date rejection list and malformed-decimal rejection list, plus
  existing decimal-length, leading-zero, sign, width and near-EOF fallback
  coverage.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                                    |
| -------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| `src/aigen_raw.c`                                                    | SSE2 digit conversion, single-pass DEC2, SWAR date and local scan state |
| `tests/test_raw.c`                                                   | Date/decimal boundary, filter, lazy and malformed-input fixtures        |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Raw parse policy row, closure, receipts and digest                      |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths                   |
