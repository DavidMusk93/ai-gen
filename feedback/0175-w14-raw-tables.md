---
id: "0175"
title: "Wave 14: DEC2 mask tables, compact field types and SSE2 date extraction"
status: done
priority: P0
area: [fullchain, raw-scan, simd, host-kernel, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Remove the DEC2 dot with precomputed whole-byte masks and shifts, replace per-field column checks with a one-byte type sentinel, and evaluate ten-byte dates with one SSE2 range validation and one pmaddwd year/month/day extraction."
compat: "Exact raw grammar and fallback paths are unchanged: 9..11 byte DEC2, signed, wide and malformed fields keep SWAR or scalar parsing; skipped and compact-lazy columns keep their mapping and count semantics; non-SSE2 hosts keep SWAR dates."
---

# Wave 14: DEC2 mask tables, compact field types and SSE2 date extraction

## Summary

- The Wave 13 profile still had raw scan at 6388 ms of 9335 ms execute
  time (68%). A schema microbenchmark split q1 lineitem parsing (`531 ms`)
  into delimiter-loop overhead (`214 ms`), four DEC2 columns (`~179 ms`),
  date (`~53 ms`) and string slices (`~32 ms`); the DEC2 path still executed
  four variable shifts and a separate whole/column metadata load per field.
- Added `raw_dec2_low_mask[length]` and `raw_dec2_shift[length]` tables in
  `src/aigen_raw.c`: 4..8 byte DECIMAL(15,2) fields compact the bytes above
  the dot with one constant `>> 8`, shift the compacted digits to the high
  bytes with one table shift and pad low bytes from the existing
  `raw_digit_pad` table, then reuse the SSE2 eight-digit converter. Longer
  fields, signs and malformed input keep the exact SWAR/scalar fallbacks.
- Compressed `RawParser.field_type` to `uint8_t` and added an internal
  `RAW_FIELD_SKIP` sentinel set by skipped and compact-lazy columns;
  `raw_store_field` no longer loads and tests `field_column[field]` per
  field. The column map remains for error messages, filtered slices and lazy
  decode, and eager/filtered/lazy observable state is unchanged.
- Vectorized `raw_parse_date_fast` on SSE2: one eight-byte range check and
  one `pmaddwd` with weights `[1000, 100, 10, 1, 10, 1, 10, 1]` produce year
  and month/day together; non-SSE2 hosts keep the scalar SWAR checks, and
  both reuse the civil-day table and `days_from_civil`.
- Microbenchmark against Wave 13 source on the q1 schema: all 7 columns
  `537 -> 471 ms` (`-12.3%`), q8 mixed I32/DEC2 schema
  `396 -> 363 ms` (`-8.3%`), DEC2-only q1 `396 -> 354 ms` (`-10.6%`) and
  date-only q1 `275 -> 265 ms` (`-3.6%`) after the combined changes.
- Paired SF2 profile A/B against Wave 13 on core 37: compile totals
  `319.2 -> 319.5 ms` (`+0.09%`),
  execution totals `9341.7 -> 8911.9 ms`
  (`-429.8 ms`, `-4.60%`), with q1
  `741.3 -> 675.9 ms` (`-8.83%`), q8
  `585.1 -> 552.1 ms` (`-5.63%`), q9
  `897.6 -> 839.2 ms` (`-6.50%`), q3
  `573.9 -> 534.9 ms` (`-6.79%`) and q5
  `558.8 -> 529.8 ms` (`-5.19%`).
- Scan node savings remain the main attribution: q1 scan0
  `529.6 -> 463.7 ms`, q9 scan7 `493.0 -> 447.6 ms`,
  q8 scan11 `394.9 -> 364.3 ms`, q3 scan2
  `369.5 -> 337.2 ms` and q5 scan10
  `339.9 -> 313.1 ms` in the paired profile A/B.
- Added a decimal-width fixture in `tests/test_raw.c` covering lengths
  4..8, leading zeros and the 99999.99 maximum through the new mask tables;
  existing date boundary/lazy/filter/malformed fixtures stay green.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.101946-0.349371` of DuckDB time (`2.86x-9.81x
  faster`); all `<= 0.50`. Previous range was `0.108-0.359`.
- Worst is `q16 SF1` at `0.349371` (was `0.358936`);
  fastest `q14 SF2` at `0.101946`; q1 SF1/SF2
  `0.173687` / `0.167120`; q3 SF1/SF2 `0.190328` / `0.191474`;
  q5 SF1/SF2 `0.217363` / `0.204843`; q8 SF1/SF2
  `0.186657` / `0.180506`; q9 SF1/SF2 `0.212531` / `0.218606`;
  q12 SF1/SF2 `0.162421` / `0.164204`; q15 SF1/SF2
  `0.107526` / `0.103759`; q21 SF1/SF2
  `0.239461` / `0.234596`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `320.2 -> 320.5 ms` (A/B paired
  medians `319.2 -> 319.5 ms`); execute range
  `48-848 ms`; scan node profile totals
  `6388.0 -> 5932.5 ms`.
- Receipts and profile are bound to source digest `f37f1110b7d1b1ff7150fb561273d66048297fe581b964595cd9af2950317efc` and binary
  SHA-256 `07fd57dbd8bc282f56390027f7abb7e813dbc98d6a955d5941a8cc5cb462d655`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Local differential fuzz of 500,000 DEC2 and 300,000 date strings matched
  the scalar parsers; new decimal width fixture plus existing date/decimal/
  lazy/filter/near-EOF coverage stay green.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                                 |
| -------------------------------------------------------------------- | -------------------------------------------------------------------- |
| `src/aigen_raw.c`                                                    | DEC2 mask tables, compact field types, skip sentinel and SSE2 dates  |
| `tests/test_raw.c`                                                   | Decimal width mask fixture plus existing date/decimal fallback tests |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Raw parse policy row, closure, receipts and digest                   |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths                |
