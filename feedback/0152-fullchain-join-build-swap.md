---
id: "0152"
title: "Full-chain semi/anti join build-swap: stream the larger scan chain and hash the materialized side"
status: done
priority: P0
area: [fullchain, join, semi-join, scan, policy, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Stream a larger semi/anti scan/filter chain into a swapped probe kernel while hashing the smaller materialized side, avoiding large filtered-table materialization and oversized build hashes."
compat: "Adds generated swapped semi/anti build and probe kernels, bitmap marking and left-order compaction, raw-row-bound chain preference policy, profile join mode 2, fused join/group fact accounting and regime; query semantics and timing protocol stay unchanged."
---

# Full-chain semi/anti join build-swap: stream the larger scan chain and hash the materialized side

## Summary

The profile ranked tiled operator fusion and join layout next. Q4 was the
largest remaining join chain: lineitem scan plus filter materialized 7.58M
rows and then hashed all 7.58M rows to probe only 115k left rows.

This round adds a generic streamed semi/anti join build-swap path:

- when scan/filter chains compete on both sides of a semi/anti join, the
  lane compares raw row bounds and streams the larger side;
- the materialized opposite side is hashed as build and a generated swap
  probe kernel marks matching build rows in a bitmap;
- output compaction emits left-schema semi/anti rows in exact left order;
- swapped kernels are generated only for structurally eligible right scan
  chains so unrelated semi/anti joins pay no JIT compile cost.

A narrow two-column dense chain admission extension regressed q13 by about
5% and was reverted; the three-column gate stays. Fused join and group
nodes now still count in join/group facts, not only fused operator rows.

All 44 receipts remain exact with ratios 0.139853-0.579473
of DuckDB time (previous 0.140076-0.571586).

### Join-swap design

| Component                                                 | Role                                                                                 |
| --------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| `include/aigen_rel_codegen.h`, `src/aigen_rel_codegen.c`  | Swapped semi/anti build/probe kernels, `match_flags` IO field and eligibility helper |
| `include/aigen_rel_lane.h`, `src/aigen_rel_lane.c`        | Chain preference, swapped join execution, bitmap compaction and profile mode 2       |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`    | Pure join stream order decision over raw row bounds                                  |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | Fused join/group fact accounting, swapped probe fact and regime                      |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`             | Policy boundaries and semi/anti swapped fixtures with duplicates and fallback        |

### Verification gates

- `make test`: local C suites pass including swapped join kernels.
- Remote `test_rel` and `test_rel_kernel` pass, including semi/anti
  duplicate-key, left-order and declined-chain fallback fixtures.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 11.
- Local ASAN/UBSAN raw and relational tests pass.
- Framework profile: 22 SF2 cases, 0 failures, digest `7932e675c3785e2cbb1dec139a058f647591e32faaa9fcd9cadf819870977cb2`.
- Swapped semi/anti joins: 1 queries (Q4); 1 joins; build rows 115376; probe rows 7584083; output rows 105917.
- Q4 ratios: SF1 0.305007 -> 0.260109; SF2 0.304757 -> 0.252461.
- Refreshed suite at digest `7932e675c3785e2cbb1dec139a058f647591e32faaa9fcd9cadf819870977cb2`: 46 scenarios, 22 queries, 46 wins, worst 0.395972, geomean 0.029528 (33.87x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.233331/0.254065, write 0.285298/0.287535.
- Changed-line coverage: 373/432 executable changed C lines (86.34%).
- Code-lint, `make lint-docs`, `check-public-tree.py`, `git diff --check`, nmem-lint pass.

## Architecture / Flow

```text
+--------------------------------------+
| layer: plan chain candidates         |
| compare raw row bounds per join      |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: swapped semi/anti probe       |
| stream larger scan, hash other side  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: left-order output compaction  |
| bitmap marks preserve exact answers  |
+--------------------------------------+
```

## Results

The refreshed 44 receipts span 0.139853-0.579473 of DuckDB time
(previous round 0.140076-0.571586).

| Query | ai-gen ms | Ratio    | Speedup | Previous |
| ----- | --------: | -------: | ------: | -------: |
| Q1    | 874.1     | 0.223526 | 4.47x   | 0.223463 |
| Q2    | 92.9      | 0.282022 | 3.55x   | 0.280432 |
| Q3    | 752.7     | 0.267255 | 3.74x   | 0.267438 |
| Q4    | 589.9     | 0.252461 | 3.96x   | 0.304757 |
| Q5    | 803.6     | 0.298219 | 3.35x   | 0.298145 |
| Q6    | 426.0     | 0.186362 | 5.37x   | 0.186332 |
| Q7    | 1011.3    | 0.331420 | 3.02x   | 0.330481 |
| Q8    | 936.8     | 0.295902 | 3.38x   | 0.297766 |
| Q9    | 1242.7    | 0.306996 | 3.26x   | 0.310105 |
| Q10   | 524.9     | 0.195268 | 5.12x   | 0.197363 |
| Q11   | 98.9      | 0.315295 | 3.17x   | 0.321441 |
| Q12   | 729.9     | 0.198906 | 5.03x   | 0.200056 |
| Q13   | 259.9     | 0.277809 | 3.60x   | 0.280790 |
| Q14   | 326.2     | 0.139853 | 7.15x   | 0.140076 |
| Q15   | 336.8     | 0.144977 | 6.90x   | 0.145271 |
| Q16   | 143.4     | 0.504327 | 1.98x   | 0.506741 |
| Q17   | 722.7     | 0.366367 | 2.73x   | 0.367581 |
| Q18   | 544.0     | 0.201279 | 4.97x   | 0.200231 |
| Q19   | 550.2     | 0.169914 | 5.89x   | 0.169387 |
| Q20   | 461.3     | 0.185704 | 5.38x   | 0.185267 |
| Q21   | 1017.7    | 0.336448 | 2.97x   | 0.336256 |
| Q22   | 94.8      | 0.237941 | 4.20x   | 0.242763 |

## Decision log

| Observation                                                       | Decision                                                         |
| ----------------------------------------------------------------- | ---------------------------------------------------------------- |
| Q4 streamed 7.58M filtered rows while hashing the same 7.58M side | Stream the larger chain and hash the smaller materialized side   |
| Both sides of semi/anti join can form chains                      | Compare raw row bounds with a pure policy tie-break              |
| Swapped chain must preserve semi/anti left-schema order           | Mark build-row hits in a bitmap, then compact left rows in order |
| Unused swap kernels increased q22 JIT compile time                | Emit swapped kernels only for eligible right scan/filter chains  |
| Narrow two-column dense chain regressed q13                       | Revert policy extension; keep minimum column gate and early skip |
| Fused join/group nodes were omitted from join/group facts         | Count detailed facts and fused operator rows together            |

## Remaining Unknowns

- Q17 still materializes a 12M-row scan shared by its group and dependent
  join probe; partial materializing fan-out remains a future design.
- Inner/left join build-side swap requires output-order mapping and remains
  separate from the order-preserving semi/anti bitmap path.
- Q21 build-heavy inner joins still hash the larger side for exact output
  order; join build/probe layout remains a candidate.
- Profile facts remain single-run node timings without hardware counters
  or cross-run variance.

Next candidates ranked by the framework: scan_tiled_operator_fusion, source_tiled_scan_filter_fusion, scan_multi_consumer_fusion, small_build_domain_probe, codegen_compile_budget, group_compact_state_layout.
