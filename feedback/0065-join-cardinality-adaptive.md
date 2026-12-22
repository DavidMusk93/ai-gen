---
id: "0065"
title: "Join iteration: build order is not locality, cardinality-driven runtime filter, aligned threads"
status: done
priority: P0
area: [join, runtime-filter, measurement, orchestration]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Choose join runtime filter and parallel layout from admitted cardinality/load, and compare parallel Q3 with aligned ai-gen workers and DuckDB threads"
compat: "Join kernel ABI and exactness are unchanged; adaptive runtime filter has --runtime-filter/--no-runtime-filter overrides, and the grid retains low_hash and no-filter controls."
---

# Join iteration: order, cardinality and resource alignment

## Summary

Three join-direction experiments were run as alternating paired grids with
the predeclared 1% margin and relMAD at most 10%.

First, the parallel slot-partition grid compared the existing `low_hash`
(`slot = key & mask`) candidate with the multiply-shift control.

Sequential-looking slot assignment was slower at both scales: SF1 28.849 vs
27.106 ms (+6.43% for `low_hash`), SF2 57.304 vs 55.756 ms (+2.78%).

Build order alone is not locality; sparse/wrapped keys and four
slot-partition owners make the low-hash distribution worse, so
`shared4_slots_c32_defer_entry` is carried and `low_hash` stays as a

rejected control.

Second, runtime filter is not a global win. A ten-point grid swept build
cardinality (orders date cutoff) and table capacity for SF1, plus SF2 at 4M
capacity.

We derive `load = build_groups / capacity` and
`reject = 1 - build_groups / build_rows`, then `score = load * reject`. The
default policy enables `runtime_filter` when `score >= 0.23`:

- SF1 capacity 1M: cut8500 score 0.2223 selects off (filter was 0.58% slower and
  the pair was already unresolved); cut8600 score 0.2562 selects on (-3.52%);
  cut9203 score 0.3573 selects on (-22.78%); cut9500 score 0.3408 selects on
  (-30.24%).
- SF1 capacity 2M and SF2 capacity 4M: scores 0.1787 down to 0.0646 select off,
  and every forced-on arm was slower (+10.99% to +26.37%).

Third, parallel Q3 now aligns resource counts: ai-gen workers and DuckDB
threads are both 4, both engines are pinned to the same four physical cores
(16-19), and `auto_plan` rejects receipts where workers, DuckDB

threads, or affinity size disagree.

Grid candidates now expose their top-10 answer and compact flags, so
`compare_q3.py` verifies the parallel answer key-by-key against DuckDB
rather than only checking the single-partition baseline.

## Architecture / Flow

```text
graph: flat
[admitted plan: build groups, build rows, capacity, probe.rows]
                                  |
             [load = build_groups / capacity]
             [reject = 1 - build_groups / build_rows]
                                  |
                  [score = load * reject >= 0.23]
                                  |
        [runtime_filter on/off] + [threads = workers = affinity size]
                                  |
       [paired grid: build order, filter, parallel slot-partition layout]
                                  |
       [compare_q3: exact top-10 vs DuckDB on same cores; auto_plan gates]
```

`aigen_join_bench` computes `load`, `reject` and `score` after the reference
join and records the adaptive decision in every bench receipt;
`--runtime-filter` and `--no-runtime-filter` force either arm for sweeps.

The grid continues to control `runtime_filter` per candidate and emits the
selected candidate's `answer`, `compact_sums` and `compact_counts`.

`compare_q3.py` accepts a core range sized to `--threads`, waits for every
pinned core to be quiet before and after, records the aligned
thread/affinity configuration, and checks the DuckDB top-10 answer for both

baseline and grid arms.

`auto_plan.py` requires receipt threads to match the manifest, workers and
DuckDB threads to match protocol threads, affinity length to match threads,
and all scenarios to share host model/logical CPUs/kernel in the

suite.

## Code targets

| Target                                              | Change                                                                                          |
| --------------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| `src/aigen_join_bench.c`                            | Parse `--build-cutoff-days`, adaptive runtime-filter score with threshold 0.23, sweep overrides |
| `src/aigen_join_grid.c`                             | Emit grid candidate `answer`, `compact_sums` and `compact_counts` metadata                      |
| `scripts/compare_q3.py`                             | Multi-core affinity and per-core quiet gate; grid top-10 verification; compact flag propagation |
| `scripts/auto_plan.py`                              | Thread/worker/affinity alignment and declared-thread checks in receipt and suite gates          |
| `docs/receipts/join-buildlocality-2026-12-18/`      | SF1/SF2 build-order grid receipts and auto-plan decisions                                       |
| `docs/receipts/join-filter-cardinality-2026-12-18/` | Ten filter cardinality/load grid receipts and plans                                             |
| `docs/receipts/tpch-suite-aligned-2026-12-18/`      | Eight-scenario aligned suite receipts, manifest and `plan-suite.json`                           |

## Evidence

Build order and locality (4 slot-partition owners, same compact c32 layout):

| Scale | low_hash ms | multiply-shift ms | low_hash delta | Decision                       |
| ----- | ----------: | ----------------: | -------------: | ------------------------------ |
| SF1   | 28.849      | 27.106            | +6.43%         | reject low_hash, carry control |
| SF2   | 57.304      | 55.756            | +2.78%         | reject low_hash, carry control |

Runtime filter cardinality/load sweep (filter on vs off, both compact c32):

| Case               | Build groups | Load   | Reject | Score  | Filter on ms | Filter off ms | Delta vs off | Adaptive |
| ------------------ | -----------: | -----: | -----: | -----: | -----------: | ------------: | -----------: | -------- |
| SF1 cap1M cut8500  | 288583       | 0.2752 | 0.8076 | 0.2223 | 35.835       | 35.630        | +0.58%       | off      |
| SF1 cap1M cut8600  | 350593       | 0.3344 | 0.7663 | 0.2562 | 37.130       | 38.483        | -3.52%       | on       |
| SF1 cap1M cut9203  | 726663       | 0.6930 | 0.5156 | 0.3573 | 58.383       | 75.610        | -22.78%      | on       |
| SF1 cap1M cut9500  | 912538       | 0.8703 | 0.3916 | 0.3408 | 84.464       | 121.085       | -30.24%      | on       |
| SF1 cap2M cut9203  | 726663       | 0.3465 | 0.5156 | 0.1786 | 57.261       | 51.592        | +10.99%      | off      |
| SF1 cap2M cut9500  | 912538       | 0.4351 | 0.3916 | 0.1704 | 76.092       | 66.792        | +13.92%      | off      |
| SF1 cap2M cut9800  | 1099755      | 0.5244 | 0.2668 | 0.1399 | 89.008       | 75.317        | +18.18%      | off      |
| SF1 cap2M cut10000 | 1224577      | 0.5839 | 0.1836 | 0.1072 | 94.687       | 77.716        | +21.84%      | off      |
| SF1 cap2M cut10200 | 1349500      | 0.6435 | 0.1003 | 0.0646 | 100.113      | 79.223        | +26.37%      | off      |
| SF2 cap4M cut9203  | 1455819      | 0.3471 | 0.5147 | 0.1787 | 131.021      | 106.967       | +22.49%      | off      |

The 0.23 threshold separates the smallest building case (cut8500, where
filter cannot repay its probe overhead) from cut8600, and keeps every
high-capacity or SF2 case off; it is a score on admitted quantities, not a

query-name switch. Grid receipts keep all ten pairs, including the SF1 cap1M
cut8500 unresolved result.

Final eight-scenario aligned suite (same host, shared source digest, zero
unresolved, all quiet/eligible, all answers checked against DuckDB):

| Scenario  | Threads | ai-gen ms | DuckDB ms | Ratio    | Runtime filter |
| --------- | ------: | --------: | --------: | -------: | -------------- |
| Q1 SF1    | 1       | 5.836     | 248.448   | 0.023489 | n/a            |
| Q1 SF2    | 1       | 11.591    | 490.952   | 0.023609 | n/a            |
| Q3 SF1    | 1       | 55.194    | 71.474    | 0.772218 | adaptive on    |
| Q3 SF2    | 1       | 102.028   | 157.277   | 0.648717 | adaptive off   |
| Q3 SF1 t4 | 4       | 25.695    | 32.018    | 0.802507 | grid off       |
| Q3 SF2 t4 | 4       | 53.580    | 58.790    | 0.911381 | grid off       |
| Q6 SF1    | 1       | 2.776     | 23.911    | 0.116088 | n/a            |
| Q6 SF2    | 1       | 5.682     | 46.787    | 0.121442 | n/a            |

`auto_plan.py --suite` reports geometric-mean ratio 0.202830 (4.93x), eight
wins, worst ratio 0.911381 (Q3 SF2 t4), `matches_tree: true` and verdict
**bounded-specialized-suite**.

`general_sota` remains false: only 3 of 22 TPC-H queries are represented, Q3
lacks the customer mktsegment predicate, ai-gen times the join/aggregate
kernel while DuckDB timing includes SQL grouping/order/limit, and

both arms exclude parsing, loading, compilation and warmup.

## Verification gates

All grid candidates are exact and eligible with zero mismatched groups; grid
receipts retain both kept and rejected arms.

The suite manifest declares thread counts for each scenario, `auto_plan.py`
verifies workers, DuckDB threads and affinity size all align, and the
four-thread receipts use cores 16-19 with compact sums/counts recorded

as true.

`make test-suite-tools` (11 auto-plan tests and compare_q3 security/affinity
tests), `make test-flow-tools`, `make test`, `make test-filc`,
`make test-asan`, `make test-lane`, `make check-policy`, `make verify`,

`make release-flow`, md-lint, code-lint and `scripts/check-public-tree.py`
are required before commit.

Existing join formal models still cover compact count admission and
timed-clear phase contracts; the kernel codegen is unchanged.

## Decision log

| Observation                                                         | Decision                                                                                            |
| ------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| low_hash slower than multiply-shift at both scales                  | Reject low_hash; keep it in the grid as a build-order control instead of assuming sequential layout |
| Filter wins with cap1M and cut8600/9203/9500 but loses at cap2M/SF2 | Select runtime filter from score = load * reject with threshold 0.23; keep overrides for sweeps     |
| cut8500 score 0.2223 is below 0.23 and filter was slightly slower   | Adaptive selects off; keep the grid pair unresolved rather than forcing a resolved claim            |
| Parallel Q3 compared workers=4 with DuckDB threads=4                | Require aligned workers, DuckDB threads and affinity size in auto_plan; reject mismatches           |
| Grid candidate top-10 was not checked before                        | Emit grid answers and check them against DuckDB for baseline and grid arms                          |
| Q3 SF1 t1 and both t4 cases win; worst ratio 0.911381               | Keep bounded-suite verdict; general SOTA still requires all 22 TPC-H queries and client predicates  |
