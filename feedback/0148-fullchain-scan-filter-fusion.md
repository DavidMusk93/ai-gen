---
id: "0148"
title: "Full-chain tiled scan/filter fusion: tile reader, policy admission, dense compaction and updated candidate loop"
status: done
priority: P0
area: [fullchain, scan, filter, fusion, policy, profiling, optimization-loop, fair-duel]
created: 2026-12-24
updated: 2026-12-24
target_gain: "Implement the framework-ranked tiled scan/filter fusion generically: stream raw TSV tiles, evaluate the compiled filter on cache-hot tile columns, and materialize only selected rows without weakening strict parsing"
compat: "Adds raw tile reader API, scan/filter fusion lane path, fusion policy decision and mode facts, updates rule catalog and refreshes all 44 full-chain, suite, Parquet and framework profile/plan artifacts at the new source digest."
---

# Full-chain tiled scan/filter fusion: tile reader, policy admission, dense compaction and updated candidate loop

## Summary

The prior framework ranked `source_tiled_scan_filter_fusion` first because
scan plus filter dominated full-chain node time. This round implements
that generic mechanism without query-name branches:

- `aigen_raw_tile_open/next` streams 2048-row tiles with strict validation
  of every projected field and keeps the mapping alive for string slices;
- the JIT filter kernel runs directly on tile columns and admitted tiles
  compact surviving rows into dense output columns with an identity map;
- `aigen_rel_policy_scan_filter_fuse` admits fusion only when the first
  tile has at least 64 rows and at most half pass; high-pass filters keep
  the direct scan plus selection path;
- profile facts now record fused scan/filter rows and modes; the rule
  catalog adds the `scan_filter_fused` regime and advances the next
  candidate to `scan_tiled_operator_fusion`.

The raw delimiter loop also keeps local field state in one tight SSE2
mask loop, improving both tile scans and normal direct scans. All 44
receipts remain exact with ratios 0.214727-0.570958 of
DuckDB time (previous 0.229702-0.596684).

### Fusion design

| Component                                                         | Role                                                                                     |
| ----------------------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| `include/aigen_raw.h`, `src/aigen_raw.c`                          | Tile reader API, mapping handoff, strict parse loop                                      |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`            | Sample-based fusion admission policy and filter mode values                              |
| `src/aigen_rel_lane.c`                                            | Single-consumer scan/filter detection, tile filter runs, dense compaction, profile split |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`         | Fused facts, regime and next candidate rules                                             |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c` | Tile error lines, policy boundaries, multi-tile fusion digest and profile modes          |

### Verification gates

- `make test`: all local C suites pass including tile reader, policy and
  multi-tile fusion fixtures.
- Remote `test_raw`, `test_rel`, `test_rel_kernel` pass.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 7.
- Local ASAN/UBSAN raw and relational tests pass.
- Framework profile: 22 SF2 cases, 0 failures, digest `99f09478434a9cbc2612fc979861de749280b578616a788cd3ae5a7782568e59`.
- Fused filters: 26 filters across 18 queries (Q2, Q3, Q4, Q5, Q6, Q7, Q8, Q9, Q10, Q12, Q14, Q15, Q16, Q17, Q19, Q20, Q21, Q22); 123403968 input rows compacted to 16216851 selected rows.
- Refreshed suite at digest `99f09478434a9cbc2612fc979861de749280b578616a788cd3ae5a7782568e59`: 46 scenarios, 22 queries, 46 wins, worst 0.405878, geomean 0.029652 (33.72x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.234073/0.256373, write 0.283129/0.289970.
- Code-lint, `make lint-docs`, `check-public-tree.py`, `git diff --check`, nmem-lint pass.

## Architecture / Flow

```text
+--------------------------------------+
| layer: raw TSV tile reader           |
| 2048-row buffers, strict validation  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: JIT filter on tile columns    |
| sample policy admits selective rows  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: dense compaction + identity   |
| rejected rows never materialize      |
+--------------------------------------+
```

## Results

The refreshed 44 receipts span 0.214727-0.570958 of DuckDB
time (previous round 0.229702-0.596684).

- Q6 SF2: 0.240347 -> 0.223574
- Q10 SF2: 0.266901 -> 0.248462
- Q12 SF2: 0.233599 -> 0.216157
- Q14 SF2: 0.250702 -> 0.231092
- Q19 SF2: 0.281467 -> 0.256945

Full SF2 table:

| Query | ai-gen ms | Ratio    | Speedup | Previous |
| ----- | --------: | -------: | ------: | -------: |
| Q1    | 955.1     | 0.244688 | 4.09x   | 0.252023 |
| Q2    | 97.4      | 0.293525 | 3.41x   | 0.307610 |
| Q3    | 789.7     | 0.280273 | 3.57x   | 0.286166 |
| Q4    | 716.5     | 0.306955 | 3.26x   | 0.312305 |
| Q5    | 851.3     | 0.318038 | 3.14x   | 0.324113 |
| Q6    | 508.3     | 0.223574 | 4.47x   | 0.240347 |
| Q7    | 1155.5    | 0.378895 | 2.64x   | 0.389227 |
| Q8    | 978.6     | 0.308774 | 3.24x   | 0.317791 |
| Q9    | 1266.1    | 0.318180 | 3.14x   | 0.329297 |
| Q10   | 667.9     | 0.248462 | 4.02x   | 0.266901 |
| Q11   | 95.7      | 0.311751 | 3.21x   | 0.331286 |
| Q12   | 787.2     | 0.216157 | 4.63x   | 0.233599 |
| Q13   | 321.2     | 0.350160 | 2.86x   | 0.349944 |
| Q14   | 538.1     | 0.231092 | 4.33x   | 0.250702 |
| Q15   | 592.0     | 0.253298 | 3.95x   | 0.267799 |
| Q16   | 141.8     | 0.489535 | 2.04x   | 0.505058 |
| Q17   | 760.1     | 0.387062 | 2.58x   | 0.395957 |
| Q18   | 718.0     | 0.262105 | 3.82x   | 0.273843 |
| Q19   | 837.7     | 0.256945 | 3.89x   | 0.281467 |
| Q20   | 705.0     | 0.281826 | 3.55x   | 0.287583 |
| Q21   | 1040.8    | 0.343552 | 2.91x   | 0.349991 |
| Q22   | 121.5     | 0.311356 | 3.21x   | 0.320416 |

## Decision log

| Observation                                                        | Decision                                                                                                       |
| ------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------- |
| Framework ranked tiled scan/filter fusion first from profile facts | Implement generic tile reader + lane fusion path with policy admission                                         |
| High-pass filters would pay compaction copy without rejecting rows | Policy samples first tile and declines when pass ratio exceeds half                                            |
| Filter outputs compile against a selection map ABI                 | Fused dense output carries an identity map so downstream kernels remain unchanged                              |
| Raw parser loop dominated both direct and tile scans               | Keep delimiter processing in one tight SSE2 mask loop with local field state                                   |
| Implemented lever must leave candidate set                         | Record fused filter rows/mode facts, add `scan_filter_fused` regime and rank `scan_tiled_operator_fusion` next |

## Remaining Unknowns

- Fusion admission uses the first tile's pass ratio; a future grid should
  test adaptive thresholds and multi-tile sampling variance.
- `scan_tiled_operator_fusion` is the next ranked hypothesis; it still needs
  a generic implementation and paired receipts.
- Profile facts remain single-run node timings without hardware counters
  or cross-run variance.
