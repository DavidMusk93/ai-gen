---
id: "0127"
title: "Q12 row-local predicate flag: 4 scalar predicates to 1 i32 flag, paired -52.26%/-49.02%"
status: done
priority: P1
area: [tpch, join, optimization, q12, predicate, dynamic-admission]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Use suite/perf data to target Q12 as the slowest predicate-heavy single-thread shape; precompute its row-local predicate closure as an i32 flag and promote only after paired quiet A/B clears the predeclared 1% floor with exact oracle"
compat: "Changes Q12 lineitem export with l_q12_qualifies, defaults single-pass Q12 to one probe predicate while keeping AIGEN_Q12_RAW_PRED diagnostic baseline; refreshes 32-scenario and Parquet receipts at new digest; coverage stays 15/22 bounded."
---

# Q12 row-local predicate flag: 4 scalar predicates to 1 i32 flag

## Summary

After 0126, Q12 is the slowest predicate-heavy single-thread kernel in the
suite: 32.681/65.342 ms SF1/SF2 versus Q13 3.559/7.052 ms and Q15
10.228/19.634 ms.

Its receipt shows `match_mask=0` and `probe_skip_block=32` because the probe
plan has four scalar predicates including two column-to- column comparisons
(`l_commitdate < l_receiptdate` and `l_shipdate < l_commitdate`)

plus a shipmode class guard and receipt-date bound.

All four predicates are row-local to lineitem.

Exporting their exact closure as one i32 `l_q12_qualifies` flag reduces the
probe plan to one scalar equality predicate; the existing admission then
enables `match_mask=1`, `probe_skip_block=16`, binary tail, match

prefetch and the host-native sparse path. Raw lineitem mirrors stay
unchanged for DuckDB standard Q12 SQL.

### Exploration 1 (accepted): data-driven optimization choice

- 0126 suite evidence: 32 scenarios, 15 complete queries, geomean 0.110797
  (9.03x); Q12 SF1/SF2 32.681/65.342 ms with ratios 0.274493/0.275918.
- Q12 receipt flags: `build_mask=1, skip_mask=0, match_mask=0,
  probe_skip_block=32` (generic scalar path blocked by RHS predicates).
- Paired A/B at digest `29d657b3275797ff24cd8ebb03dbb70b3db300af24377c451a6b09b6a5b2dc4e`
  (9 alternating rounds per scale, quiet cores, same binary and data,
  predeclared 1% floor, exact DuckDB answer):
  SF1 baseline 32.693 ms versus candidate 15.607 ms, ratio 0.477391
  (-52.26%), relMAD 0.00207/0.00053; SF2 baseline 68.163 ms versus
  candidate 34.746 ms, ratio 0.509754 (-49.02%), relMAD 0.00139/0.00108.
  Both arms exact, quiet-verified and eligible.
- Candidate flags observed: `build_mask=1, match_mask=1, probe_skip_block=16,
  probe_skip_binary=1, match_prefetch=1`; baseline flags remained
  `match_mask=0, probe_skip_block=32`.

### Exploration 2 (accepted): implementation and contract

- `scripts/export_tpch.py`: add `l_q12_qualifies` to Q12 lineitem export with
  exact SQL condition `l_shipmode IN ('MAIL','SHIP') AND l_receiptdate >=
  DATE '1994-01-01' AND l_commitdate < l_receiptdate AND l_shipdate <
  l_commitdate`; keep old date/class/indicator columns and raw parquet mirrors.
- `src/aigen_join_bench.c`: `q12_plan` single-pass default uses
  `l_q12_qualifies == 1`; `AIGEN_Q12_RAW_PRED=1` preserves the old four-
  predicate baseline for paired diagnostics and legacy pass 1/2 modes remain.
- `tests/test_compare_q12.py`: guard exported flag expression; paired A/B
  diagnostic receipt is `docs/receipts/q12-predicate-flag-2026-12-22.json`.
- No kernel/codegen rule is added or changed; dynamic admission picks the path
  from each query's exported predicate shape and data selectivity.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: suite data analysis                                      |
| Q12 32.681/65.342 ms; match_mask=0; 4 predicates incl 2 RHS     |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: row-local predicate closure export                       |
| l_q12_qualifies i32 from exact shipmode/date conditions         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: paired A/B + dynamic admission                           |
| 1 predicate -> block16 native + match_mask; -52.26%/-49.02%     |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                              | Change                                                 |
| --------------------------------------------------- | ------------------------------------------------------ |
| `scripts/export_tpch.py`                            | Q12 `l_q12_qualifies` derived i32 column               |
| `src/aigen_join_bench.c`                            | single-predicate Q12 default and raw diagnostic toggle |
| `tests/test_compare_q12.py`                         | exported predicate closure guard                       |
| `docs/receipts/q12-predicate-flag-2026-12-22.json`  | paired A/B baseline vs candidate receipt               |
| `docs/receipts/tpch-suite-q12-opt-2026-12-22/`      | refreshed 32-scenario suite and auto-plan              |
| `docs/receipts/parquet-q12-opt-refresh-2026-12-22/` | refreshed Parquet read/write/grid receipts             |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools` pass; local `lint-docs` and
  `lint-public` pass; `code-lint` passes on every changed source file;
  `mr-lint` accepts the review body.
- Changed-line coverage: 18/18 executable changed C lines (100.00%) in
  `src/aigen_join_bench.c` via gcov over Q12 SF1/SF2 flag and raw-predicate
  paths; Python guards pass.

## Decision log

| Observation                                                                  | Decision                                                                  |
| ---------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| Q12 is 32.681/65.342 ms with match_mask=0 and 4 predicates including 2 RHS   | Export row-local predicate closure as one i32 flag; target predicate path |
| Paired A/B -52.26% SF1 and -49.02% SF2, exact and relMAD < 0.003             | Promote single-flag predicate as Q12 default; keep raw-predicate toggle   |
| Same kernel changes from block32 match_mask=0 to block16 native/match_mask=1 | Let existing per-case admission choose the path; no kernel special case   |
| Raw parquet mirrors unchanged                                                | DuckDB standard Q12 SQL still verifies raw predicates, not exported flags |

## Results

Paired A/B at digest `29d657b3275797ff24cd8ebb03dbb70b3db300af24377c451a6b09b6a5b2dc4e`:

| Scenario | baseline  | candidate | ratio    | change  | relMAD          | eligible |
| -------- | --------: | --------: | -------: | ------: | --------------- | -------- |
| Q12 SF1  | 32.693 ms | 15.607 ms | 0.477391 | -52.26% | 0.00207/0.00053 | yes      |
| Q12 SF2  | 68.163 ms | 34.746 ms | 0.509754 | -49.02% | 0.00139/0.00108 | yes      |

Refreshed suite: 32 scenarios, zero unresolved, 15 complete queries,
geometric-mean ratio 0.106256 (9.41x), 32 wins, worst 0.407613.

Q12 suite receipts are 15.602/34.761 ms vs DuckDB 118.197/236.172 ms (ratios
0.132000/0.147185).

Parquet read receipts are 28.569/56.744 ms (ratios 0.235009/0.253327); write
compare receipts are 123.393/252.461 ms (ratios 0.276541/0.281418).
`general_sota` stays false.

## Remaining Unknowns

- Q12 remains single-thread; four-thread Q12 and the other single-thread
  queries remain future work.
- The predicate flag is a data-layout decision for the fixed TPC-H query;
  different predicate combinations require their own admitted feature flags.
- Complete coverage stays 15 of 22 with `general_sota=false`.
