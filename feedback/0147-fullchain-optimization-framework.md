---
id: "0147"
title: "Full-chain optimization framework: policy module, node profiles, declarative rules and bounded heap top-N"
status: done
priority: P0
area: [fullchain, framework, policy, profiling, optimization-loop, topn, fair-duel]
created: 2026-12-24
updated: 2026-12-24
target_gain: "Make full-chain optimization repeatable: profile facts feed pure runtime policy and ranked generic hypotheses that only paired receipts can admit"
compat: "Adds runtime policy decisions, optional node profile API, AIGEN_REL_PROFILE_OUT bench output, framework scripts/tests and bounded heap top-N; source digest changes and all 44 full-chain plus suite/Parquet receipts are refreshed."
---

# Full-chain optimization framework: policy module, node profiles, declarative rules and bounded heap top-N

## Summary

The previous rounds improved hotspots but still used ad-hoc profiling
scripts. This round turns the loop into repository infrastructure:

- `aigen_rel_policy` owns pure runtime decisions (sorted group mode,
  group/join bucket counts, bounded top-N heap admission) over normalized
  facts with no query-name branches;
- opt-in per-node profile telemetry (`aigen_rel_lane_run_profile` and
  `AIGEN_REL_PROFILE_OUT`) records rows, buckets, mode, decisions and
  timings without adding clock calls to the normal lane path;
- `scripts/fullchain_profile.py` collects oracle-verified profile suites;
  `scripts/fullchain_opt.py` normalizes facts, matches a declarative rule
  catalog and emits ranked candidate hypotheses plus admission gates;
- policy-driven bounded heap top-N replaced full sorting for small limits;
  Q10 SF2 top-N fell to 0.449 ms
  (Q10 ratio 0.2708 -> 0.2669).

The committed demo profile covers all 22 TPC-H queries at SF2
(22 cases, digest `8376cc467144a635cc6de6ff3f3495f1df37ca6a4335186f4f37d6e8b34317ba`).

Its ranked plan's leading candidate is `source_tiled_scan_filter_fusion`:
global scan share is about 75%, so the next iteration targets generic
scan/filter fusion rather than a query-specific patch.

### Framework design

| Component                                              | Role                                                                     |
| ------------------------------------------------------ | ------------------------------------------------------------------------ |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c` | Pure policy for group mode, bucket counts and top-N heap                 |
| `include/aigen_rel_profile.h`, `src/aigen_rel_lane.c`  | Opt-in per-node profile ABI with mode/bucket/selections facts            |
| `src/aigen_rel_bench.c`                                | Writes profile JSON after the timed window when env is set               |
| `scripts/fullchain_profile.py`                         | Runs case manifests and writes `profile-suite.json`                      |
| `scripts/fullchain_opt.py`                             | Facts, declarative rules, ranked candidates, admission gates             |
| `tests/test_fullchain_opt.py`, `tests/test_rel.c`      | Query-identity independence, framework CLI, policy and stable heap tests |

### Policy decisions

- Group sorted probe selects hash-free sequential groups; bucket policy is
  1.25x input rows.
- Join bucket policy uses 2x build rows when probe dominates and 1.25x when
  build dominates.
- Top-N policy admits a bounded heap when `limit <= 1024` and
  `rows >= 4 * limit`; ties break by logical row order to match stable sort.

### Rule-driven next step

Rules operate only on normalized facts; query and scale labels are attached
after matching. Current candidate ranking from the 22-query SF2 profile:

- regimes: `bounded_topk_heap_admitted`, `probe_heavy_join_buckets`, `shared_selection_filter`, `sorted_group_sequential`
- leading candidate rules: `source_tiled_scan_filter_fusion`, `codegen_compile_budget`, `small_build_domain_probe`, `group_compact_state_layout`
- `next_action`: `measure_candidate`

Candidate hypotheses are not promotions. They must become generic mechanisms
and pass exact paired receipts, quiet-core checks and suite/Parquet refresh.

## Architecture / Flow

```text
+--------------------------------------+
| layer: opt-in node profiles          |
| rows, buckets, modes, timing facts   |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: policy + declarative rules    |
| generic facts -> ranked hypotheses   |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: paired admission gates        |
| exact oracle, quiet core, receipts   |
+--------------------------------------+
```

## Verification gates

- `make test`: all local C suites pass, including policy decisions and
  heap top-N stable tie ordering.
- Remote `test_raw`, `test_rel`, `test_rel_kernel` pass.
- Framework tests `tests/test_fullchain_opt.py` pass (6 tests).
- Local ASAN/UBSAN relational tests with policy/heap pass.
- Code-lint: changed C/header/test/script files report pass, zero findings.
- Changed-line coverage: 206 of 223 executable changed lines (92.38%) measured with gcov over `test_raw`, `test_rel`, `test_rel_kernel`, 22-query SF1 smoke and a profile-mode Q10 run.
- Framework profile: 22 SF2 cases, 0 failures, digest `8376cc467144a635cc6de6ff3f3495f1df37ca6a4335186f4f37d6e8b34317ba`.
- Full-chain receipts: 11 alternating quiet-core rounds for all 22 queries at SF1/SF2; all 44 exact, eligible, quiet-verified.
- Refreshed suite at digest `8376cc467144a635cc6de6ff3f3495f1df37ca6a4335186f4f37d6e8b34317ba`: 46 scenarios, 22 queries, 46 wins, worst 0.398365, geomean 0.029593 (33.79x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.232703/0.255913, write 0.284723/0.286388.
- `make lint-docs`, `check-public-tree.py`, `git diff --check`, nmem-lint pass.

## Results

The refreshed 44 receipts span 0.229702-0.596684 of DuckDB
time (previous round 0.230038-0.593370);
the policy/top-N change is intentionally behavior-preserving outside heap
admission. Full SF2 table:

| Query | ai-gen ms | Ratio  | Speedup |
| ----- | --------: | -----: | ------: |
| Q1    | 988.1     | 0.2520 | 3.97x   |
| Q2    | 101.5     | 0.3076 | 3.25x   |
| Q3    | 804.5     | 0.2862 | 3.49x   |
| Q4    | 727.9     | 0.3123 | 3.20x   |
| Q5    | 867.5     | 0.3241 | 3.09x   |
| Q6    | 548.7     | 0.2403 | 4.16x   |
| Q7    | 1187.3    | 0.3892 | 2.57x   |
| Q8    | 1011.0    | 0.3178 | 3.15x   |
| Q9    | 1313.7    | 0.3293 | 3.04x   |
| Q10   | 718.1     | 0.2669 | 3.75x   |
| Q11   | 102.2     | 0.3313 | 3.02x   |
| Q12   | 848.8     | 0.2336 | 4.28x   |
| Q13   | 324.7     | 0.3499 | 2.86x   |
| Q14   | 583.4     | 0.2507 | 3.99x   |
| Q15   | 622.3     | 0.2678 | 3.73x   |
| Q16   | 142.4     | 0.5051 | 1.98x   |
| Q17   | 777.4     | 0.3960 | 2.53x   |
| Q18   | 745.2     | 0.2738 | 3.65x   |
| Q19   | 915.6     | 0.2815 | 3.55x   |
| Q20   | 717.1     | 0.2876 | 3.48x   |
| Q21   | 1056.1    | 0.3500 | 2.86x   |
| Q22   | 125.9     | 0.3204 | 3.12x   |

## Decision log

| Observation                                            | Decision                                                               |
| ------------------------------------------------------ | ---------------------------------------------------------------------- |
| Ad-hoc temp profiling scripts were required each round | Add lane profile API, bench env output, profile/plan scripts and tests |
| Policy choices lived in lambda-free C conditionals     | Centralize pure facts-to-decision policy module with tests             |
| Small-limit top-N sorted all rows                      | Admit bounded heap by policy with stable logical tie-break             |
| Query-specific heuristics do not generalize            | Rules ignore query/scale keys; tests rename identity to verify         |
| 75% of remaining SF2 node time is scan + filter        | Framework ranks tiled scan/filter fusion as next candidate             |

## Remaining Unknowns

- Candidate scores rank investigation order from single-run node profiles;
  hardware counters and cross-run variance are not yet in profile facts.
- Tiled scan/filter fusion and compact group state remain candidates from
  the demo plan; they need generic implementations and paired receipts.
- The heap policy threshold (`limit <= 1024`, `rows >= 4 * limit`) is a
  first principled bound and should be calibrated against a future grid.
