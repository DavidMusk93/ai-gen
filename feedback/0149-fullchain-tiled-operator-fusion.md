---
id: "0149"
title: "Full-chain tiled scan-to-operator streaming: deferred filter chains, persistent group/join offsets and admission fallback"
status: done
priority: P0
area: [fullchain, scan, operator-streaming, codegen, policy, optimization-loop, fair-duel]
created: 2026-12-24
updated: 2026-12-24
target_gain: "Implement the framework-ranked tiled scan-to-operator fusion generically: stream raw tiles through a single-consumer filter chain into persistent group or join-probe kernels with policy admission and scan/filter fallback"
compat: "Adds persistent group_last/out_rows kernel state, deferred single-consumer chain execution, operator-streaming admission policy, profile fused/mode facts and refreshed receipts/plan/docs at the new source digest."
---

# Full-chain tiled scan-to-operator streaming: deferred filter chains, persistent group/join offsets and admission fallback

## Summary

The prior framework ranked `scan_tiled_operator_fusion` first from
scan-dominated profiles. This round implements it generically:

- a single-consumer scan -> filter* -> group/join-probe chain is deferred
  to its terminal node so build inputs are ready;
- 2048-row raw tiles stream through filters directly into persistent
  group or join-probe kernels with no full scan column materialization;
- generated group kernels initialize `out_rows` and persist sorted state
  via `io.group_last`; join probe kernels append from `io.out_rows`;
- admission requires at least three scan columns and either a high-pass
  first-tile sample or at least 12 MiB of estimated dense filter output;
- declined chains and unsorted group violations fall back to the previous
  scan/filter compaction path instead of a slower fully-normal path.

All 44 receipts remain exact with ratios 0.215343-0.593962
of DuckDB time (previous 0.214727-0.570958).

### Streaming design

| Component                                                 | Role                                                                                                 |
| --------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| `include/aigen_rel_codegen.h`, `src/aigen_rel_codegen.c`  | Persistent group `out_rows`/`group_last` and join probe `out_rows` offsets                           |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`    | Row-bound gate plus column/high-pass/dense-byte admission policy                                     |
| `src/aigen_rel_lane.c`                                    | Chain detection, deferred execution, tile filter ping-pong selection, group/join streaming, fallback |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | Operator-stream facts, regime and candidate clearing                                                 |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`             | Policy boundaries, sorted/hash group chains, join chains and unsorted fallback                       |

### Verification gates

- `make test`: local C suites pass including policy gates and fusion tests.
- Remote `test_raw`, `test_rel`, `test_rel_kernel` pass, including 3000-row
  multi-tile group, fallback, filtered join and direct join fixtures.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 8.
- Local ASAN/UBSAN raw and relational tests pass.
- Framework profile: 22 SF2 cases, 0 failures, digest `8d5e4144ff9eb282833a6e741a1a44f206c8572f1072db61582c217f7215f804`.
- Operator streaming: 13 queries (Q1, Q2, Q3, Q5, Q7, Q8, Q9, Q10, Q11, Q18, Q19, Q20, Q21); 8 streaming filters; 18 join and 2 group terminals; 87146527 operator input rows.
- Refreshed suite at digest `8d5e4144ff9eb282833a6e741a1a44f206c8572f1072db61582c217f7215f804`: 46 scenarios, 22 queries, 46 wins, worst 0.402054, geomean 0.029641 (33.74x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.233789/0.256325, write 0.289645/0.292897.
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
| layer: tile filter chain selection   |
| ping-pong selection vectors          |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: persistent group/join kernels |
| out_rows offsets, sorted group_last  |
+--------------------------------------+
```

## Results

The refreshed 44 receipts span 0.215343-0.593962 of DuckDB time
(previous round 0.214727-0.570958).

| Query | ai-gen ms | Ratio    | Speedup | Previous |
| ----- | --------: | -------: | ------: | -------: |
| Q1    | 874.5     | 0.224096 | 4.46x   | 0.244688 |
| Q2    | 97.1      | 0.290528 | 3.44x   | 0.293525 |
| Q3    | 764.4     | 0.267233 | 3.74x   | 0.280273 |
| Q4    | 723.3     | 0.309660 | 3.23x   | 0.306955 |
| Q5    | 852.8     | 0.314560 | 3.18x   | 0.318038 |
| Q6    | 507.9     | 0.222870 | 4.49x   | 0.223574 |
| Q7    | 1146.6    | 0.376584 | 2.66x   | 0.378895 |
| Q8    | 965.1     | 0.309317 | 3.23x   | 0.308774 |
| Q9    | 1245.1    | 0.309077 | 3.24x   | 0.318180 |
| Q10   | 650.4     | 0.242306 | 4.13x   | 0.248462 |
| Q11   | 99.2      | 0.322654 | 3.10x   | 0.311751 |
| Q12   | 790.2     | 0.217984 | 4.59x   | 0.216157 |
| Q13   | 326.6     | 0.350395 | 2.85x   | 0.350160 |
| Q14   | 542.9     | 0.231458 | 4.32x   | 0.231092 |
| Q15   | 592.1     | 0.254411 | 3.93x   | 0.253298 |
| Q16   | 143.4     | 0.493598 | 2.03x   | 0.489535 |
| Q17   | 775.0     | 0.395843 | 2.53x   | 0.387062 |
| Q18   | 699.8     | 0.257435 | 3.88x   | 0.262105 |
| Q19   | 830.7     | 0.255317 | 3.92x   | 0.256945 |
| Q20   | 695.7     | 0.278438 | 3.59x   | 0.281826 |
| Q21   | 1041.4    | 0.346016 | 2.89x   | 0.343552 |
| Q22   | 120.8     | 0.310084 | 3.22x   | 0.311356 |

## Decision log

| Observation                                                           | Decision                                                                      |
| --------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| Scan dominates after filter fusion; single-consumer chains can stream | Defer chain to terminal group/join and stream raw tiles through filters       |
| Group/join kernels always started output at row zero                  | Initialize `out_rows` from io and persist sorted `group_last` across tiles    |
| Early chain attempt regressed small/selective chains                  | Add column, high-pass and 12 MiB dense-output admission policy                |
| Policy decline lost previous scan/filter compaction                   | Fallback runs scan/filter fusion first, then terminal normally                |
| Implemented lever must leave candidate set                            | Record fused stream rows/operator rows and `scan_tiled_operator_fused` regime |

## Remaining Unknowns

- Multi-consumer scans (two streaming consumers from one scan) remain
  unfused and still rank `scan_tiled_operator_fusion` in the next plan.
- Declined selective chains (dense output under 12 MiB) still rank the same
  candidate; a future threshold grid can tune admission by join build size.
- Profile facts remain single-run node timings without hardware counters
  or cross-run variance.
