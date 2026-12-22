---
id: "0071"
title: "Granule-level runtime filter: -71% when build key range is narrow, +10% overhead on broad Q3 range"
status: done
priority: P0
area: [join, runtime-filter, granule, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Move runtime filtering ahead of row probes by skipping 256-row probe granules outside the passing build key range"
compat: "Plan gains granule_filter; validation requires non-decreasing probe key, scalar hash probe, no block predicate/sorted merge. Broad key ranges reject it in auto-plan because the check does not pay."
---

# Granule-level runtime filter

## Summary

ClickHouse 26.7 pushes right-table keys into left-table granule pruning. This
iteration implements the analogous admission in the generated join kernel:

- validation computes the passing build key min/max from the build predicates
  (after the build predicate columns are resolved) and requires the probe key
  column to be non-decreasing;
- the scalar hash probe processes probe rows in 256-row granules; at a granule
  boundary it loads the first and last probe key and skips the whole granule when
  `last_key < build_min` or `first_key > build_max`;
- the skip path advances the probe row index to the granule end without loading
  predicate columns, keys, bloom bits or table slots for rows inside the skipped
  granule;
- validation rejects granule mode with batching, block predicate, sorted merge,
  or unsorted probe keys. The 256-row granule is fixed and the check is emitted
  only when the plan sets `granule_filter`.

Two paired 21-round grids at the predeclared 1% margin isolate the scenario
boundary:

| Scenario                                                    | Baseline ms | Granule ms | Delta   | relMAD (base/gran) | Decision              |
| ----------------------------------------------------------- | ----------: | ---------: | ------: | -----------------: | --------------------- |
| Standard Q3 SF1 cutoff 9203 (build keys span 1..6,000,000)  | 65.279      | 71.950     | +10.21% | 0.009 / 0.007      | reject for broad keys |
| Clustered build keys (`o_orderkey < 300000`, 74,999 groups) | 23.335      | 6.694      | -71.32% | 0.021 / 0.048      | carried by auto-plan  |

In standard Q3 the date predicate passes 726,663 of 1.5M orders spread
across the whole 1..6M orderkey domain, so every probe granule overlaps the
build key range and the extra granule header check is pure overhead

(+10.2%). With clustered build keys the 256-row probe granules beyond the
last passing build key are skipped wholesale: probe time drops from 23.335
ms to 6.694 ms with exact results.

The first clustered run measured granule relMAD 0.113 (above the 0.10 gate)
and was retried with the same 21-round protocol; the retried receipt is
stable at 0.048.

A copy of the run is not promoted; only the stable receipt is carried.

`aigen_join_bench` exposes `--build-key-cutoff` to run the clustered-key
experiment (build predicate on `o_orderkey < cutoff`) and `AIGEN_GRANULE=1`
for direct diagnostics.

The grid candidate `baseline_compact_c32_granule_hoist` records
`granule_filter` in the receipt.

Auto-plan keeps the plain baseline for standard Q3 and carries granule
pruning for the clustered scenario; the kernel does not auto-enable granule
mode on the standard suite because the admitted key range there is too

broad.

## Architecture / Flow

```text
graph: flat
[build predicates resolved] -> [passing build key min / max]
                                      |
[probe key non-decreasing validated]
                                      |
[scalar probe: 256-row granule]
     |  last_key < min or first_key > max
     |---------------------------------------> [skip granule: no predicate/key/table loads]
     |
     +---------------------------------------> [normal probe row + bloom/table/accum]
                                      |
[auto-plan: broad Q3 range rejects +10.2%; clustered keys carries -71.3%]
```

## Code targets

| Target                                        | Change                                                                                     |
| --------------------------------------------- | ------------------------------------------------------------------------------------------ |
| `include/aigen_join.h`                        | `granule_filter` flag plus layout granule key range/flag                                   |
| `src/aigen_join.c`                            | Granule admission validation and passing-build min/max scan after build predicates resolve |
| `src/aigen_join_codegen.c`                    | Scalar probe granule blocks (`probe.granule`, check, skip) and probe phi advance           |
| `src/aigen_join_bench.c`                      | `--build-key-cutoff` clustered-key experiment and `AIGEN_GRANULE` diagnostic               |
| `src/aigen_join_grid.c`                       | `baseline_compact_c32_granule_hoist` candidate and `granule_filter` receipt field          |
| `tests/test_join_kernel.c`, `Makefile`        | `AIGEN_GATE_GRANULE` exactness gate                                                        |
| `scripts/compare_q3.py`                       | Propagate `granule_filter` into engine config                                              |
| `docs/receipts/join-architecture-2026-12-18/` | Standard and clustered granule grids plus auto-plan decisions                              |

## Verification gates

- `AIGEN_GATE_GRANULE=1 ./build/test_join_kernel`: 1,500 groups exact; validation
  accepts ordered probe keys and the skip path preserves answers.
- Standard Q3 grid: both arms exact/eligible, relMAD <= 0.009, auto-plan carries
  the baseline and rejects granule for this shape.
- Clustered-key grid: both arms exact/eligible, granule 6.694 ms vs 23.335 ms
  (-71.3%), relMAD 0.048, auto-plan carries granule.
- Full repository gates and final suite rerun before commit.

## Decision log

| Observation                                                               | Decision                                                                                         |
| ------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------ |
| ClickHouse 26.7 skips left granules using right-side keys                 | Implement 256-row scalar-probe granule min/max pruning behind `granule_filter`                   |
| Standard Q3 build keys span full probe key domain                         | Reject granule on standard Q3 (+10.2% overhead); keep baseline in auto-plan                      |
| Clustered build key predicate (`o_orderkey < 300000`) skips most granules | Carry granule candidate (-71.3%); keep `--build-key-cutoff` experiment for reproductions         |
| First clustered run relMAD 0.113 above 0.10                               | Treat as unstable and retry; stable receipt relMAD 0.048 is the carried evidence                 |
| Guard computes min/max after build predicate columns resolve              | Initial placement before predicate resolution made max=6M and skipped nothing; fixed and regated |
