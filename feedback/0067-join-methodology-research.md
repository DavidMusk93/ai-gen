---
id: "0067"
title: "Join methodology and research roadmap: industry architecture, theory, and paired evidence"
status: done
priority: P0
area: [join, methodology, research, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Record the reusable optimization method and the ordered research directions before implementing them"
compat: "Documentation-only note; no kernel or plan change."
---

# Join methodology and research roadmap

## Summary

The join work reached a useful plateau with the hash kernel: Q3
single-thread SF1 is 48.518 ms (0.6754x DuckDB) and the eight-scenario
geometric mean is 0.194351 (5.15x), while the table probes and build random

accesses still dominate. The next gains are unlikely to come from tuning the
same hash loop.

This note records the method the project is committing to and the ordered
research directions, grounded in the user's guidance: learn from industry
architecture, use mathematical theory to prune designs, and let paired

measurements decide.

Three method rules anchor the work:

1. **Look outward before inventing.** Read established join implementations and
   research (ClickHouse, DuckDB, fidx/pidx theory) and translate their
   architecture into hypotheses that can be admitted by the plan and measured
   on this repo's corpus.
2. **Use theory and closed-form cost models first.** Information-theoretic lower
   bounds, monotonicity/ordering properties, and end-to-end cost formulas reject
   designs cheaply; proxy metrics and local micro-wins are not enough.
3. **Let paired receipts decide.** Every candidate changes one variable, runs
   alternating paired rounds with the predeclared 1% margin and relMAD <= 10%,
   and keeps rejected arms and receipts. Verdicts stay honestly bounded to the
   scenarios measured.

## Ordered research directions

| Order | Direction                              | Why now and concrete evidence                                                                                                                                                                                                                                                                                                                                                                   | Admission and fallback                                                                                                                                                                               | Success gate                                                                                                                       |
| ----- | -------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| 1     | Sorted merge join                      | Real data is ordered: SF1 orders 1.5M strictly increasing orderkey 1..6M, SF2 orders 3M 1..12M; lineitem SF1 6.0M / SF2 12.0M non-decreasing on the same key. A diagnostic two-pointer merge prototype measured 26.303 ms SF1 and 53.096 ms SF2 versus 48.518/92.823 ms for the current hash suite (about 1.84x/1.75x) with O(1) table memory.                                                  | Plan checks build key strictly increasing, probe key non-decreasing, and passing build count <= capacity; otherwise hash is the fallback.                                                            | Exactness against the hash oracle, promoted only if paired grid wins; later key-range parallel merge is a separate measured round. |
| 2     | ClickHouse-style concurrent build      | ClickHouse 25.1 uses a 256-bucket two-level hash: build rows are split by hash into buckets, each bucket is filled concurrently, then buckets are merged and probed through a shared table; 25.2 removes build mutex contention. The current shared-table builders race by design and slot-partition owners still contend on shared paths (feedback/0029, 0030, 0065).                          | Bucket ownership gives race-free concurrent build; measured against `shared4_slots_c32_defer_entry` at SF1/SF2 four threads and single-thread overhead.                                              | Exactness plus four-thread gains that do not regress single-thread; rejected variants keep receipts.                               |
| 3     | Theory-driven filters and table layout | fidx/pidx experience: closed-form end-to-end cost model beats proxy metrics; information theory fixes static filter bits and explains Ribbon/Xor vs Bloom trade-offs; do not store derivable fields; Elias-Fano lost because of pointer overhead; 0.5% noise rule. The current blocked bloom is still a per-key random word; a denser static filter or dense-key rank-select/bitmap may cut it. | Admit only when the closed-form bound predicts a win before coding; compare blocked bloom, static Ribbon/Xor, and dense-key structures under the same paired grid.                                   | A measured filter/table branch that wins or a documented rejection bound; no proxy-only promotion.                                 |
| 4     | Granule/block-level runtime filter     | ClickHouse 26.7 pushes right-table keys into left-table granule pruning (reported 6.2x/4.6x fewer rows, 9.4x less data, 8.8x less memory), and packs row refs (12% speedup, 15% memory; UInt64 INNER 21%/38%); 25.10 adds lazy column replication and bloom PREWHERE (2.1x/7x lower memory).                                                                                                    | Current runtime filter rejects at row level after reading the probe row; add block/granule key range or bloom summary pruning before scanning the granule, admitted only from data order/statistics. | Paired receipt showing fewer scanned rows/bytes and lower latency on skewed/selective predicates without changing answers.         |
| 5     | Multi-table TPC-H and cost-based order | The suite still covers only 3 of 22 TPC-H queries and one partial join shape (feedback/0063); general SOTA stays false. ClickHouse 26.11 DPsub cost-based join optimizer and the algorithm family (hash, parallel_hash, grace_hash, full_sorting_merge, partial_merge, direct) show the multi-way design space.                                                                                 | Extend corpus and plans to genuinely multi-table queries; use closed-form cardinality/cost estimates to choose join order and physical algorithm (sorted merge vs hash vs grace).                    | New query scenarios with exact answers, aligned resources, and a suite verdict whose coverage boundary is honest.                  |

## Architecture / Flow

```text
graph: flat
[industry architecture + theory: ClickHouse, DuckDB, fidx]
                         |
                         v
[plan admission: ordering, cardinality, statistics, lower bounds]
                         |
                         v
[sorted merge] [two-level bucket] [static/dense filter] [granule pruning]
                         |
                         v
[21-round paired grid + auto_plan]
                         |
                         v
[promote winner or keep rejected receipt]
                         |
                         v
[multi-table TPC-H + cost-based join order]
```

## Code targets

| Target                                       | Change                                                                                  |
| -------------------------------------------- | --------------------------------------------------------------------------------------- |
| `feedback/0067-join-methodology-research.md` | This method and roadmap note                                                            |
| Subsequent `feedback/0068+` notes            | One note per implemented direction with paired evidence, rejected arms and decision log |
| `include/aigen_join.h`, `src/aigen_join*`    | Plan flags and codegen for each admitted direction, added one at a time                 |
| `docs/receipts/`                             | Grid, auto-plan and suite receipts for each direction, committed with the change        |
| nmem                                         | Durable cross-session method and roadmap memory evolving from the latest join memory    |

## Verification gates

- Each direction must first pass exactness against `aigen_join_reference` (or
  the current oracle) before timing, with `mismatched_groups == 0`.
- Paired grid: `JOIN_GRID_MARGIN=1`, 21 alternating rounds, every eligible arm
  `relative_mad <= 0.10`; `aigen_autobench` plus `scripts/auto_plan.py` decides.
- Rejected candidates keep their grid arm, samples and a rejection reason; the
  suite verdict remains `bounded-specialized-suite` and `general_sota` stays
  false until coverage justifies otherwise.
- Repository gates before commit: `make test`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, plus lane and suite tools.

## Decision log

| Observation                                                                                 | Decision                                                                                               |
| ------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------ |
| Hash plateau leaves probe/build table accesses dominant; ordered inputs are common in TPC-H | Put sorted merge join first, admitted by monotonicity and capacity, with hash fallback                 |
| ClickHouse concurrent build design separates build bucket ownership from shared probe       | Second direction: 256-bucket two-level hash versus current shared slot-range owners                    |
| fidx experience shows theory and cost models prune designs before measurement               | Third: closed-form filter/table analysis, static Ribbon/Xor and dense-key structures over proxy tuning |
| ClickHouse granule pruning shifts runtime filters before row materialization                | Fourth: block/granule-level pruning admitted from admitted data order/statistics                       |
| Only 3/22 TPC-H queries are represented; multi-way join order is unsolved                   | Fifth: extend to multi-table TPC-H and cost-based join order, keeping SOTA claims bounded              |
| User asked to persist methodology and research directions in feedback and nmem              | Write this note and a durable evolving memory before coding the directions                             |
