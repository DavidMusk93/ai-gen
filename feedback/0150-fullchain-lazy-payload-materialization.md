---
id: "0150"
title: "Full-chain lazy payload materialization: deferred numeric decode after selective fused filters"
status: done
priority: P0
area: [fullchain, scan, late-materialization, policy, optimization-loop, fair-duel]
created: 2026-12-24
updated: 2026-12-24
target_gain: "Skip decoding and validating non-predicate numeric payload columns for rows rejected by selective fused or streaming filters, without regressing eager scans"
compat: "Adds a lazy payload mask to the raw tile reader, selected-row decode APIs, lazy admission policy, scan profile lazy facts and refreshed receipts/plan/docs at the new source digest; eager fields keep strict validation."
---

# Full-chain lazy payload materialization: deferred numeric decode after selective fused filters

## Summary

Scan parse is still 74% of aggregate node time after operator streaming.
This round adds generic late materialization for selective fused paths:

- the first 2048-row tile stays eager and samples filter selectivity;
- after that sample, non-predicate numeric payload columns in a fused
  scan/filter or streaming chain are deferred when pass ratio is at most 50%;
- deferred fields store offset/length slices and decode only selected rows
  after filter selection; eager predicate fields and field counts stay strict;
- scan/filter fusion decodes selected rows directly into dense output;
- operator chains decode sparse physical-row buffers for terminal group/join;
- eager scans keep the original raw field loop with no extra branch.

All 44 receipts remain exact with ratios 0.140542-0.588068
of DuckDB time (previous 0.215343-0.593962).

### Lazy payload design

| Component                                                         | Role                                                                |
| ----------------------------------------------------------------- | ------------------------------------------------------------------- |
| `include/aigen_raw.h`, `src/aigen_raw.c`                          | Lazy mask, selected-row decode, eager fast path unchanged           |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`            | `aigen_rel_policy_scan_lazy_admit` selectivity and column gate      |
| `src/aigen_rel_lane.c`                                            | Predicate column mask, first-tile switch, dense/sparse decode       |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`            | Scan lazy flag, deferred column count and lazy rows                 |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`         | Lazy facts, `scan_lazy_payload_fused` regime and candidate clearing |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c` | Decode modes, policy boundaries and fused lazy profile              |

### Verification gates

- `make test`: local C suites pass including decoder and policy tests.
- Remote `test_raw`, `test_rel`, `test_rel_kernel` pass.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 9.
- Local ASAN/UBSAN raw and relational tests pass.
- Changed-line coverage: 213/278 executable changed C lines (76.62%) with
  gcov over raw/rel/kernel tests, 22-query SF1 smoke and profile-mode run;
  uncovered lines are alternate lazy decoder types and error/fallback paths.
- Framework profile: 22 SF2 cases, 0 failures, digest `58ab6684d87e2536ab48bd188566e9b140c2b15600cb31c6cab646cef7dd2f31`.
- Lazy payload: 18 queries (Q2, Q3, Q4, Q5, Q6, Q7, Q8, Q9, Q10, Q12, Q14, Q15, Q16, Q17, Q19, Q20, Q21, Q22); 26 scans; 46 deferred column slots; 123350720 lazy rows.
- Refreshed suite at digest `58ab6684d87e2536ab48bd188566e9b140c2b15600cb31c6cab646cef7dd2f31`: 46 scenarios, 22 queries, 46 wins, worst 0.403835, geomean 0.029464 (33.94x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.234256/0.253754, write 0.287898/0.291687.
- Code-lint, `make lint-docs`, `check-public-tree.py`, `git diff --check`, nmem-lint pass.

## Architecture / Flow

```text
+--------------------------------------+
| layer: eager predicate tile parse    |
| first 2048 rows sample selectivity   |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: lazy payload slices           |
| numeric fields decoded on selection  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: dense compact or sparse group |
| 44/44 exact; suite terminal          |
+--------------------------------------+
```

## Results

The refreshed 44 receipts span 0.140542-0.588068 of DuckDB time
(previous round 0.215343-0.593962).

| Query | ai-gen ms | Ratio    | Speedup | Previous |
| ----- | --------: | -------: | ------: | -------: |
| Q1    | 881.7     | 0.225475 | 4.44x   | 0.224096 |
| Q2    | 94.0      | 0.286007 | 3.50x   | 0.290528 |
| Q3    | 752.4     | 0.267214 | 3.74x   | 0.267233 |
| Q4    | 710.6     | 0.303770 | 3.29x   | 0.309660 |
| Q5    | 812.1     | 0.300604 | 3.33x   | 0.314560 |
| Q6    | 433.3     | 0.190124 | 5.26x   | 0.222870 |
| Q7    | 998.4     | 0.325474 | 3.07x   | 0.376584 |
| Q8    | 933.7     | 0.296398 | 3.37x   | 0.309317 |
| Q9    | 1243.6    | 0.310915 | 3.22x   | 0.309077 |
| Q10   | 521.1     | 0.194005 | 5.15x   | 0.242306 |
| Q11   | 97.0      | 0.310589 | 3.22x   | 0.322654 |
| Q12   | 731.6     | 0.201461 | 4.96x   | 0.217984 |
| Q13   | 322.9     | 0.346426 | 2.89x   | 0.350395 |
| Q14   | 327.5     | 0.140542 | 7.12x   | 0.231458 |
| Q15   | 338.7     | 0.146190 | 6.84x   | 0.254411 |
| Q16   | 140.0     | 0.491990 | 2.03x   | 0.493598 |
| Q17   | 775.5     | 0.394904 | 2.53x   | 0.395843 |
| Q18   | 707.0     | 0.258197 | 3.87x   | 0.257435 |
| Q19   | 550.9     | 0.168729 | 5.93x   | 0.255317 |
| Q20   | 461.6     | 0.185687 | 5.39x   | 0.278438 |
| Q21   | 1037.3    | 0.341786 | 2.93x   | 0.346016 |
| Q22   | 95.3      | 0.244600 | 4.09x   | 0.310084 |

## Decision log

| Observation                                             | Decision                                                            |
| ------------------------------------------------------- | ------------------------------------------------------------------- |
| Scan parse remained 74% of node time                    | Defer non-predicate numeric payload decode after selective filters  |
| Strict validation of all payload rows erased most gains | Defer payload validation to selected rows; keep eager fields strict |
| Eager parser extra branch regressed q1/q18 by 2-5%      | Reuse the existing STR slice representation for lazy fields         |
| SWAR decimal fast path regressed eager q1/q18           | Rejected; keep the existing tuned decimal parser                    |
| Implemented lever must leave candidate set              | Record lazy rows/columns and `scan_lazy_payload_fused` regime       |

## Remaining Unknowns

- Normal selection scans without fusion (q13, q17 probe side) and
  multi-consumer scans still decode payload columns eagerly.
- Deferred payload syntax is validated only for surviving selected rows;
  malformed payload in rows rejected by the filter is not inspected.
- String payload columns remain eager because slice storage is already cheap.
- Profile facts remain single-run node timings without hardware counters
  or cross-run variance.

Next candidates ranked by the framework: scan_tiled_operator_fusion, source_tiled_scan_filter_fusion, small_build_domain_probe, codegen_compile_budget, group_compact_state_layout, join_build_probe_layout.
