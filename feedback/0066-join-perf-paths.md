---
id: "0066"
title: "Perf-guided join path: blocked bloom and hoisted io pointers, while scalar block predicate loses"
status: done
priority: P0
area: [join, runtime-filter, layout, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Cut Q3 probe/build random-access and pointer-reload overhead using perf-attributed candidates with paired grid evidence"
compat: "Plan gains blocked_bloom, hoist_pointers and block_predicate; defaults promote blocked bloom (when filter is on) and hoisted pointers, while block_predicate remains a measured rejected candidate."
---

# Perf-guided join path: profile, candidates, decision

## Summary

`perf` became available on the physical host (`perf_event_paranoid=2`), so
this round started from kernel-only counters and instruction hotspots
instead of guessing.

The dominant costs at SF1 were probe/build table-access stalls and probe
bloom/pointer-reload overhead. Three candidates were implemented and
measured with 21 alternating grid pairs at the predeclared 1% margin:

- **Blocked 64-bit-word bloom** (`blocked_bloom`): one aligned word holds both
  bloom bits per key, replacing two random byte loads with one word load. At SF1
  t1 cap1M cut9203, runtime-filter-on time falls from 54.045 to 49.621 ms
  (-8.18%) and the adaptive arm reaches 47.817 ms (-11.52% vs baseline).
- **Hoisted io pointers** (`hoist_pointers`): immutable `aigen_join_io` pointer
  fields are loaded once at entry instead of reloaded in every row/chain step.
  SF1 filter-on drops from 54.045 to 51.822 ms (-4.11%); SF2 filter-off drops
  from 100.571 to 91.877 ms (-8.65%); t4 SF2 drops from 53.815 to 50.387 ms
  (-6.37%).
- **Scalar 16-row branchless predicate mask** (`block_predicate`): rejected. It
  was 55.086 vs 53.754 ms (+2.48%) with filter on and 105.982 vs 101.943 ms
  (+3.96%) with filter off. Perf measured about 2.34M branch misses per
  filter-on SF1 kernel (8.4% of branches), but the scalar mask construction,
  selects and `cttz` loop cost more than the mispredict saving; a vectorized
  mask is the next attempt, not this scalar form.

Combined adaptive default (blocked bloom when the adaptive filter is on,
hoisted pointers always) lowers the refreshed eight-scenario suite
geometric-mean ratio from 0.202830 to **0.194351 (5.15x)**, with eight wins,

zero unresolved items, `matches_tree: true`, and worst ratio 0.851300 (Q3
SF2 four-thread).

The verdict stays **bounded-specialized-suite**; `general_sota` remains
false for the same 3-of-22-query and input/timing boundaries as feedback
0063-0065.

## Perf analysis

Kernel-only diagnostic counters were collected with a temporary copy of the
bench on v41, running 40 and 80 kernel loops against pinned core 16 and
taking the per-kernel slope; `perf report` attributed instruction

hotspots on a 21-round one-candidate grid profile. Raw attribution values
are archived in `docs/receipts/join-perf-2026-12-18/perf-analysis-sf1.json`.

| SF1 t1 cap1M cut9203 | cycles | instructions | branches | branch misses | cache misses |
| -------------------- | -----: | -----------: | -------: | ------------: | -----------: |
| filter on            | 155.0M | 171.1M       | 27.9M    | 2.34M (8.4%)  | 1.23M        |
| filter off           | 209.7M | 256.5M       | 64.1M    | 2.97M (4.6%)  | 1.10M        |

Filter-on hotspots were probe bloom bit dependency (9.88%), build chain
first-slot load/test (9.74%), match-path expression multiply (2.79%), probe
predicate branch (2.15%), second bloom bit test (1.77%), probe chain

first-slot test (1.66%), and per-row probe bloom/key pointer reloads (1.60%
/ 1.28%).

Filter-off hotspots were probe chain first-slot test (11.56%), build chain
first-slot test (7.68%), match multiply (4.17%), and probe predicate branch
(3.60%).

That split motivated one-word blocked bloom, pointer hoisting, and testing
the branch-miss hypothesis explicitly.

## Candidate grids

All arms are exact and eligible with relMAD at most 0.10; 21 alternating
rounds, 1% predeclared margin.

Adaptive grid candidates compute
`score = build_attempts/capacity * (1 - build_attempts/build_rows)` and use
the same 0.23 threshold as the direct bench.

| Grid         | Baseline ms | Blocked ms | Hoist ms | Blocked+hoist ms | Adaptive ms | Decision                                     |
| ------------ | ----------: | ---------: | -------: | ---------------: | ----------: | -------------------------------------------- |
| t1 SF1 cap1M | 54.045      | 49.621     | 51.822   | 47.882           | 47.817      | adaptive carried; old baseline 13.02% slower |
| t1 SF2 cap4M | 100.571     | n/a        | 91.877   | n/a              | 91.572      | adaptive off; -8.95% vs baseline             |
| t4 SF1 cap2M | 26.018      | n/a        | 24.504   | n/a              | 24.443      | adaptive off; -6.05% vs baseline             |
| t4 SF2 cap4M | 53.815      | n/a        | 50.387   | n/a              | 50.156      | adaptive off; -6.80% vs baseline             |

The scalar block predicate arms measured 55.086 ms at SF1 filter-on and
105.982 ms at SF2 filter-off against baselines 53.754 and 101.943 ms; they
stay in the grid as rejected candidates with their samples.

Auto-plan carries the adaptive candidates at every scale/thread combination;
adjacent adaptive versus fixed blocked+hoist or hoist leads are 0.13%-0.46%,
below the 1% floor, and are kept unresolved rather than

overstated.

## Architecture / Flow

```text
graph: flat
[perf kernel counters + instruction hotspots]
           |                       |
           v                       v
[blocked 64-bit-word bloom]  [hoist immutable io pointers]
           |                       |
           +-----------+-----------+
                       |
          [adaptive runtime filter >= 0.23]
                       |
       [paired grid: blocked / hoist / combined / adaptive]
                       |
       [reject scalar block predicate; carry adaptive default]
                       |
       [eight-scenario suite; bounded-specialized verdict]
```

`emit_bloom_set` and `emit_bloom_maybe` switch to an aligned i64 word
indexed by `(h1 & (bloom_bits - 1)) >> 6` with two bit positions inside that
word; the reference implementation uses the same semantics when

`blocked_bloom` is set. `preload_io_pointers` loads immutable pointer fields
in the entry block and `pointer_slot` resolves them by offset when
`hoist_pointers` is set.

The adaptive grid candidates use `runtime_filter = -1`, inherit the admitted
score calculation in `aigen_join_grid`, and emit
`runtime_filter_policy: "adaptive-grid"` in the receipt.

New test gates cover block predicate windows, hoisted pointers and blocked
bloom against an unfiltered reference.

## Code targets

| Target                                      | Change                                                                                           |
| ------------------------------------------- | ------------------------------------------------------------------------------------------------ |
| `include/aigen_join.h`                      | Add blocked_bloom, hoist_pointers, block_predicate and the shared 0.23 score threshold           |
| `src/aigen_join.c`                          | Validate the new flags; mirror blocked bloom in the reference oracle                             |
| `src/aigen_join_codegen.c`                  | Blocked bloom emission, pointer preload cache, branchless block-predicate path                   |
| `src/aigen_join_bench.c`                    | Promote hoisted pointers and blocked bloom (when filter is on); emit new flags in the bench JSON |
| `src/aigen_join_grid.c`                     | Add blocked/hoist/block/adaptive candidates and adaptive-grid receipt policy                     |
| `scripts/compare_q3.py`                     | Propagate blocked_bloom, hoist_pointers, block_predicate and grid policy into engine_config      |
| `tests/test_join_kernel.c`, `Makefile`      | Add block-predicate, hoist and blocked-bloom exactness gates                                     |
| `docs/receipts/join-perf-2026-12-18/`       | Four grid receipts, four auto-plan decisions and perf attribution JSON                           |
| `docs/receipts/tpch-suite-perf-2026-12-18/` | Refreshed eight-scenario suite receipts, manifest and plan-suite                                 |

## Evidence

Final eight-scenario suite (zero unresolved, `matches_tree: true`, all quiet
and eligible, all Q3 top-10 answers checked against DuckDB):

| Scenario  | Threads | ai-gen ms | DuckDB ms | Ratio    | Filter / flags                     |
| --------- | ------: | --------: | --------: | -------: | ---------------------------------- |
| Q1 SF1    | 1       | 5.825     | 247.405   | 0.023544 | n/a                                |
| Q1 SF2    | 1       | 11.658    | 494.941   | 0.023554 | n/a                                |
| Q3 SF1    | 1       | 48.518    | 71.836    | 0.675400 | adaptive on, blocked+hoist         |
| Q3 SF2    | 1       | 92.823    | 155.441   | 0.597161 | adaptive off, blocked flag + hoist |
| Q3 SF1 t4 | 4       | 24.145    | 31.977    | 0.755064 | adaptive off (cap2M), hoist        |
| Q3 SF2 t4 | 4       | 50.207    | 58.977    | 0.851300 | adaptive off (cap4M), hoist        |
| Q6 SF1    | 1       | 2.697     | 23.652    | 0.114011 | n/a                                |
| Q6 SF2    | 1       | 5.703     | 45.921    | 0.124195 | n/a                                |

Geometric-mean ratio 0.194351 (5.15x), eight wins, worst 0.851300, verdict
`bounded-specialized-suite`, `general_sota: false`.

Q3 absolute medians fall from 55.194 to 48.518 ms (SF1 t1), 102.028 to
92.823 ms (SF2 t1), 25.695 to 24.145 ms (SF1 t4), and 53.580 to 50.207 ms
(SF2 t4) versus feedback 0065.

## Verification gates

All grid arms are exact/eligible with relMAD at most 0.10; rejected scalar
block-predicate arms and their samples remain in the grid receipts.

The suite manifest declares threads 1/4, workers/DuckDB threads/affinity
align, and all Q3 receipts carry the new flags and a matching `repo_digest`.

Native gates pass: `make test-suite-tools`, `make test-flow-tools`,
`make test`, `make test-filc`, `make test-asan`, `make test-lane` (including
the three new join-kernel gates), `make check-policy`, `make verify` and

`make release-flow`; md-lint, code-lint and `scripts/check-public-tree.py`
are required before commit.

No formal model change: the loop transformation preserves row windows and
ascending accumulation order, and exactness gates cover tails and windows.

## Decision log

| Observation                                                             | Decision                                                                                    |
| ----------------------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| Filter-on hotspot is two random bloom byte loads                        | Replace with one aligned 64-bit blocked-bloom word; carry when filter is on                 |
| Per-row/chain io pointer reloads dominate several hot instructions      | Hoist immutable io pointers at entry; carry always                                          |
| Scalar 16-row predicate mask has lower branch mispredicts but more work | Reject scalar form; retain as candidate and pursue vectorized mask next                     |
| Adaptive grid candidate ties fixed hoist when filter is off             | Keep adaptive policy as the single orchestration choice; record sub-1% ties unresolved      |
| Suite geomean improves to 0.194351 and worst to 0.851300                | Keep bounded-specialized-suite verdict; continue real multi-table TPC-H and resource Pareto |
