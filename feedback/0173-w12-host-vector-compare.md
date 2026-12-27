---
id: "0173"
title: "Wave 12: host SSE2 mask loops for single-leaf int32 comparison filters"
status: done
priority: P0
area: [fullchain, filter, host-kernel, simd, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Run single-leaf int32 constant or column comparison filters on an SSE2 four-lane mask loop with scalar fallbacks and dense all-pass emission."
compat: "Host vector comparisons preserve six signed comparison semantics; 64-bit/mixed columns, selection inputs and out-of-int32 constants use scalar loops, and other compound predicates stay on generated kernels."
---

# Wave 12: host SSE2 mask loops for single-leaf int32 comparison filters

## Summary

- Extended `aigen_rel_host_filter` single-leaf comparison apply with an SSE2
  four-lane mask loop when the left operand is 32-bit (int32/date), the right
  operand is a column-constant within int32 or another 32-bit column, and no
  input selection is present. EQ/NE/LT/LE/GT/GE map to SSE2 compare and xor
  masks; matched lanes compact with `_mm_movemask_ps` and `__builtin_ctz`.
- A full `0x0F` lane mask emits four row indices directly instead of running
  `ctz` four times. This dense-mask path removes the all-pass regression seen
  in the first prototype (q1 filter1 `5.66 -> 11.82 ms`) while keeping the
  selective and medium-selectivity wins.
- Scalar int32/int64 loops remain for 64-bit columns, mixed int32/int64
  column comparisons, selection inputs and out-of-int32 constants; compile
  rejection still keeps generated JIT filter kernels for unsupported shapes.
- Added profile fact `filter_host_compare_simd` and framework facts
  `filter_host_compare_simd_nodes`/`filter_host_compare_simd_rows`/
  `filter_host_compare_simd_present` with regime
  `filter_host_compare_simd_routed`; extended fused, chain, fanout and
  standalone profile flags; updated `source_tiled_scan_filter_fusion`
  disposition and added C/framework tests.
- Filter node A/B savings vs Wave 11: q4 filter3 `50.22 -> 26.52 ms`
  (`-23.70 ms`), q21 filter7 `50.16 -> 27.02 ms` (`-23.14 ms`), q12
  filter2 `27.27 -> 20.15 ms` (`-7.12 ms`), q3 filter4
  `13.94 -> 6.43 ms` (`-7.51 ms`), q21 filter9 `9.72 -> 6.42 ms`
  (`-3.30 ms`) and q1 filter1 `5.70 -> 5.26 ms`; dense constant compare
  q3 filter6 moved `25.57 -> 28.43 ms` (`+2.86 ms`), leaving q3 net
  `-2.22 ms` against filter4 savings.
- Paired SF2 profile A/B against Wave 11: compile totals
  `319.2 -> 320.2 ms`, execution totals
  `10359.8 -> 10243.8 ms` (`-116.1 ms`,
  `-1.12%`): q4 `531.3 -> 500.3 ms`
  (`-5.82%`), q21 `795.0 -> 771.3 ms`
  (`-2.98%`), q12 `682.1 -> 671.5 ms`
  (`-1.55%`) and q3 `648.8 -> 646.6 ms`
  (`-0.34%`); remaining queries stay within mixed layout noise.
- Profile records `8` host compare SIMD nodes covering `59,742,309`
  input rows across q1/q3/q4/q12/q21; single-run profile compile totals
  `320.1 -> 319.8 ms` and execute range
  `29-1007 ms`.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.117987-0.387692` of DuckDB time (`2.58x-8.48x
  faster`); all `<= 0.50`. Previous range was `0.113-0.377`.
- Worst is `q16 SF1` at `0.387692` (was `0.376933`);
  fastest `q14 SF2` at `0.117987`; q14 SF1/SF2
  `0.118020` / `0.117987`; q15 SF1/SF2 `0.127384` / `0.122498`;
  q20 SF1/SF2 `0.168703` / `0.158673`; q22 SF1/SF2
  `0.227616` / `0.201425`; q12 SF1/SF2 `0.185882` / `0.188414`;
  q21 SF1/SF2 `0.268634` / `0.258906`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `320.1 -> 319.8 ms` (A/B paired
  medians `319.2 -> 320.2 ms`); execute range
  `29-1007 ms`; profile records `8` host compare
  SIMD nodes covering `59,742,309` rows across q1/q3/q4/q12/q21.
- Receipts and profile are bound to source digest `ac078ee2a494af1e17d26a5737c28dab677d7d79ffab98d6344c3c2c15d54384` and binary
  SHA-256 `9ebe4d877d9bcaf500c20fc2dd56c8a0f97baff4478ddce23ce1edf7ad0bc837`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New host compare fixtures in `tests/test_rel.c`: all six int32 comparison
  operators (constant and same-type column operands), dense all-pass masks,
  selection mapping fallback, int64 scalar path, mixed int32/int64 column
  fallback, and range/LIKE rejection interactions. New framework test verifies
  profile facts and regime matching; all 44 refreshed exact receipts cover
  query comparison predicates.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                             |
| -------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c`                   | SSE2 vector compare helper, dense mask path and scalar fallbacks |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | `filter_host_compare_simd` profile fact and JSON field           |
| `src/aigen_rel_lane.c`                                               | Fused, chain, fanout and standalone SIMD compare flags           |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | SIMD compare facts, regime, disposition and tests                |
| `tests/test_rel.c`                                                   | Host compare compilation/apply fixtures                          |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | SIMD compare policy row, regime, closure and receipts            |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths            |
