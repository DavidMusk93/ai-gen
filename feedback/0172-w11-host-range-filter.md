---
id: "0172"
title: "Wave 11: host same-column numeric range filters with SSE2 mask loops"
status: done
priority: P0
area: [fullchain, filter, host-kernel, simd, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Run same-column numeric/date range predicates on a host bound kernel with an SSE2 four-lane mask loop for 32-bit columns and skip generated filter kernels."
compat: "Host range filters preserve typed signed comparison semantics; 64-bit columns, selection inputs and out-of-int32 bounds use scalar loops, and other compound predicates stay on generated kernels."
---

# Wave 11: host same-column numeric range filters with SSE2 mask loops

## Summary

- Added `aigen_rel_host_range` and `AIGEN_REL_HOST_FILTER_RANGE`: a top-level
  AND of a lower and upper numeric/date column-bound comparison on the same
  column compiles into one range descriptor. All four GE/GT and LE/LT
  inclusivities are admitted; cross-column conjunctions, OR, NOT, LIKE and
  arithmetic predicates stay on generated kernels.
- For 32-bit integer/date columns without input selection and with bounds
  inside int32, the apply loop compares four lanes per SSE2 vector, compacts
  set lanes with `_mm_movemask_ps` and `__builtin_ctz`, and handles the tail
  scalar. Selected rows, out-of-range constants and 64-bit columns use scalar
  int32/int64 loops; exact signed comparison semantics are unchanged.
- `aigen_rel_codegen` already skips IR for host-filtered nodes, so admitting
  a range filter also removes its generated filter kernel from JIT prep. The
  compile drops about `1.1 ms` on each admitted query.
- Added profile fact `filter_host_range` and framework facts
  `filter_host_range_nodes`/`filter_host_range_rows`/`filter_host_range_present`
  with regime `filter_host_range_routed`; the
  `source_tiled_scan_filter_fusion` disposition records the range filter split.
- Paired SF2 profile A/B against Wave 10 lowers compile totals
  `331.1 -> 320.0 ms` (`-11.1 ms`, `-3.35%`) and execution totals
  `10462.8 -> 10343.2 ms` (`-119.6 ms`, `-1.14%`): q20
  `414.9 -> 378.3 ms` (`-8.83%`), q22 `70.4 -> 64.0 ms` (`-9.07%`), q14
  `294.3 -> 268.5 ms` (`-8.79%`), q15 `303.8 -> 277.3 ms` (`-8.73%`), q7
  `905.6 -> 871.7 ms` (`-3.74%`), q8 `685.0 -> 673.8 ms` (`-1.63%`), q5
  `638.2 -> 631.1 ms` (`-1.12%`) and q4 `531.0 -> 527.9 ms` (`-0.59%`);
  q10 stays flat and remaining queries stay within mixed layout noise.
- Profile records 9 host range filter nodes covering `62,991,984` input rows
  across q4/q5/q7/q8/q10/q14/q15/q20/q22; single-run profile compile totals
  drop `329.8 -> 320.1 ms` and execute range is `29-1000 ms`.
- Iteration evidence: a first prototype compiled general DNF compound host
  filters (numeric/string AND/OR/NOT leaves with per-row leaf dispatch);
  runtime regressed q12 filter3 `111 -> 306 ms`, q19 filter2
  `118 -> 218 ms` and q7 filter11 `31 -> 57 ms` because per-row leaf dispatch
  lost to the generated short-circuit kernels. Scalar same-column range loops
  alone gave only mixed small wins (q14 `-1 ms`, q15 `-3 ms`, q10 `+4 ms`);
  adding the SSE2 four-lane mask loop and restricting admission to same-column
  numeric/date bound pairs produced stable wins.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.113113-0.376933` of DuckDB time (`2.65x-8.84x faster`); all
  `<= 0.50`. Previous range was `0.131068-0.382339`.
- Worst is q16 SF1 at `0.376933` (was `0.382339`); q16 SF2 `0.370589`;
  q14 SF1/SF2 `0.123833` / `0.113113`; q15 SF1/SF2 `0.128355` /
  `0.123905`; q20 SF1/SF2 `0.167868` / `0.159080`; q22 SF1/SF2
  `0.231362` / `0.202097`; q7 SF1/SF2 `0.277269` / `0.289591`; q8
  SF1/SF2 `0.224774` / `0.218325`; fastest q14 SF2 `0.113113`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `329.8 -> 320.1 ms` (A/B paired medians `331.1 -> 320.0 ms`);
  execute range `29-1000 ms`; profile records 9 host range filter nodes
  covering `62,991,984` rows across q4/q5/q7/q8/q10/q14/q15/q20/q22.
- Receipts and profile are bound to source digest
  `ed6f626b7511dd7dc70e9715f6e5b279604b0552f54e0f7f3b7e68bff6faba32`
  and binary SHA-256
  `9a693970b25053f4302686cd243640fbf7c582f3a0866c3a23357133f0ffaa89`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules, 18
  matched regimes including `filter_host_range_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, framework 20 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New host range fixtures in `tests/test_rel.c`: all four GE/GT and LE/LT
  bound combinations on int32, int64 range columns, selection row mapping,
  wide out-of-int32 bounds falling back to scalar, and rejection of
  cross-column conjunctions, numeric OR, negated ranges and LIKE subtrees.
  New framework test verifies profile facts and regime matching; all 44
  refreshed exact receipts cover query range predicates.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                  |
| -------------------------------------------------------------------- | ----------------------------------------------------- |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c`                   | Range descriptor, compiler, SSE2/scalar apply loops   |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | `filter_host_range` profile fact and JSON field       |
| `src/aigen_rel_lane.c`                                               | Fused, chain and standalone range profile flags       |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | Range facts, regime, disposition and tests            |
| `tests/test_rel.c`                                                   | Host range compilation/apply fixtures                 |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Range policy row, regime, closure and receipts        |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths |
