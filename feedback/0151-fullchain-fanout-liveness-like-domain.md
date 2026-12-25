---
id: "0151"
title: "Full-chain multi-lever extensibility: multi-consumer fan-out, dead-column liveness, bounded group domains and two-byte LIKE search"
status: done
priority: P0
area: [fullchain, scan, fanout, liveness, group, like, policy, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Land four orthogonal generic full-chain mechanisms in one round: multi-consumer scan fan-out, plan liveness dead-column pruning, integer key-domain group buckets and two-byte SSE2 LIKE search"
compat: "Adds fan-out/consumer/skipped-column profile facts, raw skip APIs, backward liveness masks, domain bucket policy, two-byte LIKE search, regimes/candidates and refreshed receipts/plan/docs at the new source digest; query semantics and timing protocol stay unchanged."
---

# Full-chain multi-lever extensibility: multi-consumer fan-out, dead-column liveness, bounded group domains and two-byte LIKE search

## Summary

The framework profile still shows scan parse as the dominant share, with
distinct remaining tails: q13 string predicate cost, q17 dense-key group
hashing, q18 unused scan columns and q21 two consumers of one scan.

This round lands four extensible generic mechanisms:

- a multi-consumer scan fan-out scheduler executes one tiled parse for
  multiple filter/group branches with persistent branch group states;
- backward plan liveness skips dead scan columns at raw open and tile skip
  boundaries, and skips dead columns in fused compact output;
- a pure domain-bucket policy sizes hash group tables from scanned integer
  key bounds when the dense domain is smaller than the row count;
- literal LIKE segments of length two or more use an overlapping two-byte
  SSE2 mask before checking remaining bytes.

A high-pass lazy/scan-filter admission cost model was prototyped and
reverted after q3/q4 showed hidden selected-row decode overhead; selective
`<= 50%` admission remains.

All 44 receipts remain exact with ratios 0.140076-0.571586
of DuckDB time (previous 0.140542-0.588068).

### Multi-lever design

| Component                                                         | Role                                                                       |
| ----------------------------------------------------------------- | -------------------------------------------------------------------------- |
| `include/aigen_raw.h`, `src/aigen_raw.c`                          | Skip-column masks for open and tile readers; lazy masks stay selective     |
| `src/aigen_rel.c`                                                 | Two-byte SSE2 LIKE literal search and skipped scan state entry point       |
| `src/aigen_rel_lane.c`                                            | Fan-out detection/execution/fallback, backward liveness and domain buckets |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`            | Fan-out admission and bounded group-domain bucket policy                   |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`            | Consumers, branches and skipped-column scan profile facts                  |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`         | Fan-out/dead-column facts, regimes and candidate clearing                  |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c` | Skip APIs, policy boundaries, fan-out sorted/fallback fixtures             |

### Verification gates

- `make test`: local C suites pass including skip, policy and LIKE tests.
- Remote `test_raw`, `test_rel`, `test_rel_kernel` pass.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 10.
- Local ASAN/UBSAN raw and relational tests pass.
- Framework profile: 22 SF2 cases, 0 failures, digest `aeb5911fdec39237730df5211ac55af6abad90ed14b143ebb593f5a07c437037`.
- Fan-out: 1 queries (Q21); 1 scans; 2 branches; 11997996 fan-out rows.
- Dead-column liveness: 1 queries (Q18); 2 skipped column slots; 11997996 scan rows.
- Lazy payload remains active on 18 queries with 46 deferred column slots and 123350720 lazy rows.
- Refreshed suite at digest `aeb5911fdec39237730df5211ac55af6abad90ed14b143ebb593f5a07c437037`: 46 scenarios, 22 queries, 46 wins, worst 0.407461, geomean 0.029534 (33.86x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.233210/0.255704, write 0.289890/0.290563.
- Code-lint, `make lint-docs`, `check-public-tree.py`, `git diff --check`, nmem-lint pass.

## Architecture / Flow

```text
+--------------------------------------+
| layer: plan liveness and policies    |
| dead cols, fan-out, domains, LIKE    |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: one tiled parse per scan      |
| branch filters into group states     |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: exact paired receipts         |
| 44/44 exact; suite terminal          |
+--------------------------------------+
```

## Results

The refreshed 44 receipts span 0.140076-0.571586 of DuckDB time
(previous round 0.140542-0.588068).

| Query | ai-gen ms | Ratio    | Speedup | Previous |
| ----- | --------: | -------: | ------: | -------: |
| Q1    | 872.3     | 0.223463 | 4.48x   | 0.225475 |
| Q2    | 93.3      | 0.280432 | 3.57x   | 0.286007 |
| Q3    | 755.7     | 0.267438 | 3.74x   | 0.267214 |
| Q4    | 711.1     | 0.304757 | 3.28x   | 0.303770 |
| Q5    | 805.8     | 0.298145 | 3.35x   | 0.300604 |
| Q6    | 427.0     | 0.186332 | 5.37x   | 0.190124 |
| Q7    | 1013.0    | 0.330481 | 3.03x   | 0.325474 |
| Q8    | 938.1     | 0.297766 | 3.36x   | 0.296398 |
| Q9    | 1240.3    | 0.310105 | 3.22x   | 0.310915 |
| Q10   | 525.8     | 0.197363 | 5.07x   | 0.194005 |
| Q11   | 97.8      | 0.321441 | 3.11x   | 0.310589 |
| Q12   | 727.0     | 0.200056 | 5.00x   | 0.201461 |
| Q13   | 260.7     | 0.280790 | 3.56x   | 0.346426 |
| Q14   | 325.8     | 0.140076 | 7.14x   | 0.140542 |
| Q15   | 337.2     | 0.145271 | 6.88x   | 0.146190 |
| Q16   | 141.7     | 0.506741 | 1.97x   | 0.491990 |
| Q17   | 725.6     | 0.367581 | 2.72x   | 0.394904 |
| Q18   | 545.6     | 0.200231 | 4.99x   | 0.258197 |
| Q19   | 548.7     | 0.169387 | 5.90x   | 0.168729 |
| Q20   | 462.1     | 0.185267 | 5.40x   | 0.185687 |
| Q21   | 1015.6    | 0.336256 | 2.97x   | 0.341786 |
| Q22   | 94.8      | 0.242763 | 4.12x   | 0.244600 |

## Decision log

| Observation                                               | Decision                                                                   |
| --------------------------------------------------------- | -------------------------------------------------------------------------- |
| q21 scan feeds two group branches                         | Add generic fan-out scheduler with per-branch filter/group state           |
| q18 scans two columns never read                          | Compute backward liveness and skip dead raw fields                         |
| q17/q13 dense integer group keys use 16M/4M hash slots    | Size buckets from bounded key domain when smaller than rows                |
| q13 LIKE first-byte SSE candidates mispredict             | Add overlapping two-byte SSE2 mask for segments length >=2                 |
| High-pass lazy/scan-filter extension regressed q3/q4      | Revert to selective <=50% admission; keep cost-model API conservative      |
| Implemented levers must update facts and clear candidates | Record consumers/branches/skipped columns and add fan-out/liveness regimes |

## Remaining Unknowns

- q17 join-probe branch depends on the fan-out group build, so full
  two-branch fan-out cannot run in one pass; partial materializing fan-out
  remains a future design.
- Join build/probe kernel layout and semi-join build-side swap remain
  candidates for further q4/q21 work.
- Profile facts remain single-run node timings without hardware counters
  or cross-run variance.

Next candidates ranked by the framework: scan_tiled_operator_fusion, source_tiled_scan_filter_fusion, scan_multi_consumer_fusion, small_build_domain_probe, codegen_compile_budget, group_compact_state_layout, join_build_probe_layout.
