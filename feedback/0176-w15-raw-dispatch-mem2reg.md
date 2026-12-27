---
id: "0176"
title: "Wave 15: ordered raw field dispatch, safe_end bounds and mem2reg relational kernels"
status: done
priority: P0
area: [fullchain, raw-scan, codegen, cache, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Replace the per-field type switch with ordered branch dispatch, precompute one safe_end pointer for eight-byte numeric loads, shrink the DEC2 fast range to 4..8 bytes with exact scalar fallback, and run mem2reg on generated relational kernels so loop allocas become SSA values at minimal JIT preparation cost."
compat: "Raw grammar, malformed-input errors, near-EOF loads and public columns stay exact; wider/signed DEC2 fields route to the existing scalar parser and existing short-digit fixtures cover 9..11 byte, signed and INT64_MIN values. Generated kernels apply only function(mem2reg) and keep opt_level=0; host kernels, policy facts, oracle and receipt protocol are unchanged."
---

# Wave 15: ordered raw field dispatch, safe_end bounds and mem2reg relational kernels

## Summary

- The Wave 14 profile left raw scan at 5932 ms of 8956 ms execute time
  (66%). Schema microbench split q1 SF2 `all7` at `461.8 ms`: delimiter
  overhead `224.9 ms`, DEC2 fields ~124 ms, date ~37 ms and strings ~22 ms;
  the field-type switch compiled to an indirect jump table with four extra
  instructions per field, and every numeric parse recomputed
  `start - base + 8 <= bytes` with a reloaded `base`.
- Replaced `raw_store_field`'s type `switch` with an ordered branch chain
  (`DEC2`, `I32`, `STR`, `DATE`, `I64`, `F64` after the skip-sentinel
  check). The pattern predictor handles the repeated schema sequence and
  removes the indirect-jump table load per field.
- Added `raw_safe_end(base, bytes)` once per open/tile/decode call and passed
  it through `raw_store_field`, `raw_parse_short_digits` and
  `raw_parse_dec2_fast`; bounds checks become one pointer compare instead
  of subtracting the reloaded base and adding eight on every numeric field.
- Narrowed the DEC2 table fast path to the hot 4..8 byte range with one
  unsigned range test and exact `'.'` position check; wider, signed and
  malformed fields fall back to `raw_parse_dec2_slow`. Existing short-digit
  fixtures already cover 9/11 byte widths, signed values and `INT64_MIN`.
- Generated relational kernels ran at `opt_level=0` with loop allocas
  reloaded and stored each row. Set `config.pipeline = "function(mem2reg)"`
  so LLVM promotes those allocas to SSA values while skipping the expensive
  O1-O3 pipelines; paired execution drops most on generated joins, groups
  and compound filters.
- Schema microbench against Wave 14: q1 `all7` `461.8 -> 434.1 ms`
  (`-6.0%`), q1 skip-only `224.9 -> 212.6 ms` (`-5.5%`), q1 DEC2-only
  `355.9 -> 334.6 ms` (`-6.0%`), q6 four-column `327.8 -> 308.9 ms`
  (`-5.8%`) and q8 five-column `362.3 -> 345.9 ms` (`-4.5%`).
- Isolated mem2reg A/B against the raw-only build: q1
  `651.6 -> 641.6 ms` (`-1.52%`, group
  `207.1 -> 197.2 ms`), q7
  `821.0 -> 760.6 ms` (`-7.36%`, join10
  `94.8 -> 70.0 ms`, join8
  `186.8 -> 167.4 ms`), q12
  `590.7 -> 563.6 ms` (`-4.58%`, filter3
  `115.0 -> 94.9 ms`), q19
  `439.8 -> 425.2 ms` (`-3.33%`) and q21
  `685.9 -> 677.0 ms` (`-1.29%`).
- Paired SF2 profile A/B against Wave 14 on core 37: compile totals
  `320.1 -> 327.8 ms` (`+2.41%`),
  execution totals `8908.9 -> 8646.0 ms`
  (`-262.9 ms`, `-2.95%`), with q1
  `677.0 -> 639.2 ms` (`-5.58%`), q7
  `798.4 -> 762.8 ms` (`-4.46%`), q9
  `845.9 -> 805.1 ms` (`-4.83%`), q8
  `552.2 -> 531.9 ms` (`-3.68%`) and q12
  `581.3 -> 564.3 ms` (`-2.93%`).
- Scan nodes carry the raw win: q1 scan0
  `463.7 -> 434.4 ms`, q9 scan7
  `450.4 -> 423.6 ms`, q8 scan11
  `364.1 -> 344.3 ms`, q3 scan2
  `336.9 -> 323.5 ms` and q18 scan2
  `214.9 -> 204.3 ms`.
- Rejected/iterated during Wave 15: inlining one-byte string hash/equal in
  generated group codegen increased q1 compile `9.2 -> 10.6 ms` and slowed
  q1 group `206.6 -> 213.2 ms`; adding `instcombine` or `default<O1>`
  regressed q12 filter `+26 ms` and added compile cost; tile sizes 1024 and
  4096 were within noise with q9 regressions. All were measured and not
  kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.102286-0.355049` of DuckDB time (`2.82x-9.78x
  faster`); all `<= 0.50`. Previous range was `0.102-0.349`.
- Worst is `q16 SF1` at `0.355049` (was
  `0.349371`); fastest `q14 SF2` at `0.102286`;
  q1 SF1/SF2 `0.165178` / `0.165835`; q3 SF1/SF2
  `0.185882` / `0.187517`; q5 SF1/SF2
  `0.210428` / `0.195965`; q7 SF1/SF2
  `0.253849` / `0.255690`; q8 SF1/SF2
  `0.181459` / `0.174866`; q9 SF1/SF2
  `0.202029` / `0.206639`; q12 SF1/SF2
  `0.158093` / `0.159463`; q17 SF1/SF2
  `0.239692` / `0.242589`; q19 SF1/SF2
  `0.144025` / `0.137758`; q21 SF1/SF2
  `0.235282` / `0.228834`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `320.5 -> 327.6 ms` (A/B paired
  medians `320.1 -> 327.8 ms`); execute range
  `46-811 ms`; scan node profile totals
  `5932.5 -> 5821.7 ms`.
- Receipts and profile are bound to source digest `fb1cfeb6c38d8e75af910ab33697006abf8e0c32ab2fce1c0758ce02a0136775` and binary
  SHA-256 `71dd02330c60d723386891c08efb1656d01b5bf494d97784496e24b40f85a3f1`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Existing short-digit fixture covers 4..8 byte fast paths plus 9/11 byte,
  leading-zero, signed and `INT64_MIN` scalar fallbacks and near-EOF loads;
  generated group/join/filter kernels pass exact oracle tests under the
  mem2reg pipeline.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                     | Role                                                         |
| --------------------------------------------- | ------------------------------------------------------------ |
| `src/aigen_raw.c`                             | Ordered type dispatch, safe_end bounds, 4..8 DEC2 fast range |
| `src/aigen_rel_lane.c`                        | `function(mem2reg)` JIT pipeline with opt_level=0            |
| `docs/fullchain-optimization-framework.md`    | Raw numeric parse and JIT pipeline rows                      |
| `docs/terminal-state.md`                      | Closure, receipts, digest and W15 evidence                   |
| `docs/native-fullchain.md`, `README.md`       | Refreshed fair table, range and receipt paths                |
| `docs/string-search.md`, `feedback/README.md` | Ratio row and feedback index                                 |
