---
id: "0092"
title: "Full three-table Q3 strategy sweep: build-mask-fast sorted merge without mask/blockpass pipeline"
status: done
priority: P1
area: [join, multi-table, grid, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Stop assuming the two-table Q3 promotion chain transfers to full Q3: sweep semi-aware candidates and select the measured full-Q3 winner"
compat: "Two-table Q3 keeps the blockpass promotion chain unchanged. Full Q3 selects the simpler build_mask_fast sorted merge (and parallel4 variant at four threads); no kernel codegen change, only bench strategy admission, suite receipts and documentation."
---

# Full three-table Q3 strategy sweep: build-mask-fast sorted merge

## Summary

Rounds 0088-0091 reused the promoted two-table Q3 pipeline for full Q3:
`build_mask_vec`, `match_mask`, `skip_mask`, `native_target`, `wide_skip`,
`fused_skip_match`, `block_pass_buffer`.

The full-Q3 shape has fivefold fewer build groups and about fivefold fewer
joined rows, so that promotion chain is not free.

Using the semi-aware grid (`feedback 0089`) with 21 rounds, predeclared 1%
margin and `JOIN_GRID_ROUNDS=21 JOIN_GRID_MARGIN=1`, six single-thread and
five parallel-four sorted-merge candidates were swept sequentially

(SF1/SF2, clean host). Receipts are archived in
`docs/receipts/join-fullq3-strategy-2026-12-19/`:

| Scenario       | buildmaskfast | matchmask | current blockpass | winner lead vs blockpass |
| -------------- | ------------: | --------: | ----------------: | -----------------------: |
| Q3 full SF1 t1 | 10.949 ms     | 10.981 ms | 11.688 ms         | 6.32%                    |
| Q3 full SF2 t1 | 23.115 ms     | 23.132 ms | 24.497 ms         | 5.64%                    |
| Q3 full SF1 t4 | 2.771 ms      | 2.789 ms  | 3.117 ms          | 11.10%                   |
| Q3 full SF2 t4 | 5.861 ms      | 5.925 ms  | 6.480 ms          | 9.54%                    |

The sweep winner is `sorted_merge_[parallel4_]buildmaskfast_c32_hoist` in all
four scenarios (merge_clean + build_mask + build_mask_fast + compact sums/counts
+ hoisted pointers, with no match/skip/native/wide/fused/blockpass flags).
`scripts/auto_plan.py` carries it forward in all four receipts (t4 SF2 resolves
the 1.07% lead over matchmask; the others tie-break on compile CPU). The
blockpass arm is 10-12% slower at t4 and is dropped there.

Promotion is shape-scoped: the bench sets only the build-mask-fast flags when
`plan.semi_filter` is set, leaving the two-table promotion chain untouched.
The suite runner selects the parallel4 buildmaskfast candidate.

The refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-buildmaskfast-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 11.335 ms     | 50.946 ms    | 0.222490 | 4.49x   |
| Q3 full SF2 t1 | 23.218 ms     | 97.112 ms    | 0.239084 | 4.18x   |
| Q3 full SF1 t4 | 2.984 ms      | 20.951 ms    | 0.142447 | 7.02x   |
| Q3 full SF2 t4 | 6.016 ms      | 38.676 ms    | 0.155537 | 6.43x   |
| Q1 SF1         | 5.854 ms      | 248.977 ms   | 0.023511 | 42.5x   |
| Q1 SF2         | 11.607 ms     | 495.382 ms   | 0.023431 | 42.7x   |
| Q6 SF1         | 2.920 ms      | 24.467 ms    | 0.119358 | 8.38x   |
| Q6 SF2         | 5.767 ms      | 46.697 ms    | 0.123507 | 8.10x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`c8c7877426c354e4da4904a90f7ddbb0ee2cfb04eea55dd88caecaa7dca37aa9`, eight

wins, geometric mean 0.099453 (10.05x), worst 0.239084, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`. This is the first suite geomean crossing 10x.

The 0091 suite remains archived at
`docs/receipts/tpch-suite-fullq3-semi-seq-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[semi-aware full-Q3 grid sweep: 21 rounds, margin 1%]
   |-- t1: buildmaskfast 10.949/23.115 ms beats blockpass 11.688/24.497 ms
   |-- t4: parallel4_buildmaskfast 2.771/5.861 ms beats blockpass 3.117/6.480 ms
   '-- auto_plan carries buildmaskfast in all four scenarios
                         |
[bench: if semi_filter -> buildmaskfast-only sorted merge; two-table unchanged]
[suite t4 candidate: sorted_merge_parallel4_buildmaskfast_c32_hoist]
                         |
[Q3 full SF1/SF2 t1 11.335/23.218 ms; t4 2.984/6.016 ms]
                         |
[suite geomean 0.099453 (10.05x), 8 wins, complete queries [q1,q3,q6]]
```

## Code targets

| Target                                                      | Change                                                                                      |
| ----------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| `src/aigen_join_bench.c`                                    | Full-Q3 `semi_filter` admission selects build_mask_fast without match/skip/native/blockpass |
| `docs/receipts/join-fullq3-strategy-2026-12-19/`            | Four 21-round semi-aware grid receipts and auto_plan decisions                              |
| `docs/receipts/tpch-suite-fullq3-buildmaskfast-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                                |
| `feedback/0092-full-q3-strategy-sweep.md`                   | This note                                                                                   |

## Verification gates

- Semi-aware strategy grids: 21 rounds, 1% margin, all six/five candidates
  exact and eligible; auto_plan carries buildmaskfast in all four scenarios.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.099453 (10.05x), 8 wins, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                         | Decision                                                                               |
| ------------------------------------------------------------------- | -------------------------------------------------------------------------------------- |
| Full Q3 has fewer groups/pass rows than two-table Q3                | Sweep semi-aware candidates instead of inheriting the two-table promotion chain        |
| buildmaskfast beats blockpass by 6.32%/5.64% t1 and 11.10%/9.54% t4 | Promote buildmaskfast for full Q3 only; leave two-table blockpass admission unchanged  |
| buildmaskfast vs matchmask is within 1% at t1 and t4 SF1            | auto_plan carries buildmaskfast via compile-CPU tie-break; t4 SF2 resolves it by 1.07% |
| Suite geomean 0.103301 -> 0.099453 (9.68x -> 10.05x)                | Keep new suite directory; archive 0091 and earlier receipts                            |

## Remaining Unknowns

- The full-Q3 winner is still a general sorted-merge pipeline; a semi-specific
  kernel that fuses the membership test into the build mask could go further.
- Semi rebuild is still serial (~0.11/0.21 ms t1); parallel/fused rebuild is
  the next structural option for four-thread.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- The merge position chain remains the single-thread limiter from 0087.
