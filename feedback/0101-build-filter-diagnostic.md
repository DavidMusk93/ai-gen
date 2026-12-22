---
id: "0101"
title: "Skip unroll strips and combined build filter helper rejected; no source change"
status: rejected
priority: P2
area: [join, multi-table, skip-block, build-mask, simd, diagnostics, grid]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore skip-block branchless unrolling and a combined date+semi build filter helper in one batch; keep the promoted 0100 source unchanged when candidates miss the 1% margin or regress"
compat: "Diagnostic round only. No plan/codegen/grid/test/source change; source digest remains 246635f93f57c52661cc83bd4b899cdfc7849cadb9a775fac8687144d8d7d3cf and the 0100 suite receipts stay valid. Negative grid receipts are archived under docs/receipts/join-fullq3-build-filter-diagnostic-2026-12-19/."
---

# Skip unroll strips and combined build filter helper rejected; no source change

## Summary

Round 0101 explored two post-0100 directions in one batch. Neither produced a
robust win above the 1% paired-grid margin, so the round is a documented
diagnostic with no source change.

### 1. Skip-block branchless unroll strips (rejected)

After the 0099 binary tail, the remaining probe skip cost is the per-block
branch loop. Strip-mining two/four/eight block endpoints with branchless
counting was benchmarked on real SF1/SF2 data (31 reps, fixed core):

| Skip variant                 | SF1 ms | SF2 ms | note                        |
| ---------------------------- | -----: | -----: | --------------------------- |
| `blk8bin` (0100 baseline)    | 5.078  | 10.629 | current                     |
| `u2` (two 8-row endpoints)   | 5.886  | 12.536 | slower                      |
| `u4` (four endpoints)        | 5.739  | 11.964 | slower                      |
| `u8` (eight endpoints)       | 5.100  | 10.797 | slower                      |
| `u4stop` (early-exit strips) | 5.039  | 10.759 | -0.8% SF1, +1.2% SF2; noise |

Strip mining trades loop branches for dependent loads and select chains; the
current `blk8bin` loop is already at the useful point. No code was added.

### 2. Combined build predicate + semi helper (prototype rejected and reverted)

A runtime-dispatched `aigen_build_filter_mask32` combining one i32 build
predicate (date compare) with the dense semi membership gather was
prototyped behind a temporary `build_filter_vec` plan/grid dimension.

A scalar-date microbench showed the expected 1.876/3.696 ms -> 0.635/1.324
ms gap, but the JIT's generic vector date compare was already fast, so
kernel grids are the arbiter.

Final 21-round semi-aware grids on the reverted prototype:

| Scenario       | 0100 baseline | combined helper | change | relMAD      |
| -------------- | ------------: | --------------: | -----: | ----------: |
| Q3 full SF1 t1 | 7.107 ms      | 7.092 ms        | -0.22% | 0.006       |
| Q3 full SF2 t1 | 15.301 ms     | 15.199 ms       | -0.68% | 0.003/0.004 |
| Q3 full SF1 t4 | 2.037 ms      | 2.144 ms        | +5.25% | 0.027/0.036 |
| Q3 full SF2 t4 | 4.196 ms      | 4.464 ms        | +6.39% | 0.008/0.009 |

`auto_plan` reports both t1 grids as sub-margin ties (0.22% and 0.68% leads,
resolved by compile CPU), and resolves both t4 grids to the existing
baseline.

Inlining the semi gather body into the combined helper did not change the
verdict: t1 SF1 7.083 -> 7.011 ms (-1.02%, still under 1% with drift) and t4
SF1 1.940 -> 2.044 ms (+5.36%).

The temporary helper symbol, field, grid candidates (89 -> 91), telemetry
and tests were reverted; receipts and plans are archived under
`docs/receipts/join-fullq3-build-filter-diagnostic-2026-12-19/` (including

the inline-variant t1/t4 SF1 receipts).

The t1 gain is not robust above the 1% threshold (it ranged 0.2-1.0% across
runs) and the four-thread regression is consistent, so promoting a split
t1-only helper would add ABI/config surface for noise-level gain.

The round keeps the 0100 source and suite results unchanged.

## Architecture / Flow

```text
graph: flat
[0101 probes]
  |-- skip strip-mine: blk8bin 5.08/10.63ms vs u2 5.89/12.54, u4 5.74/11.96,
  |   u8 5.10/10.80, u4stop 5.04/10.76 -> rejected
  '-- combined filter helper: t1 -0.22%/-0.68% sub-margin;
      t4 +5.25%/+6.39% slower -> rejected & reverted
        |
[no source change: main stays at 0100 digest 246635f9...]
        |
[negative receipts archived; next target: non-AVX512/t4 split or match batching]
```

## Code and receipt targets

| Target                                                          | Change                                                                         |
| --------------------------------------------------------------- | ------------------------------------------------------------------------------ |
| `docs/receipts/join-fullq3-build-filter-diagnostic-2026-12-19/` | Negative grid receipts, auto-plan ties/baseline plans, inline variant receipts |
| `feedback/0101-build-filter-diagnostic.md`                      | This note                                                                      |
| `feedback/README.md`                                            | Index entry for this rejected diagnostic round                                 |
| Source tree                                                     | No change; temporary prototype reverted to 0100                                |

## Verification gates

- Diagnostic-only: source digest unchanged
  `246635f93f57c52661cc83bd4b899cdfc7849cadb9a775fac8687144d8d7d3cf`; existing
  0100 complete-Q3 suite remains valid (geomean 0.081925, 12.21x).
- Grid receipts: all four formats exact/eligible; auto_plan evidence recorded.
- Documentation: `lint-docs` and `check-public-tree.py` pass on the added note
  and receipts; no Makefile DOCS change so the source digest is preserved.

## Decision log

| Observation                                                             | Decision                                                         |
| ----------------------------------------------------------------------- | ---------------------------------------------------------------- |
| Skip strip-mining is flat to slower (u4stop -0.8% SF1/+1.2% SF2)        | Reject; no skip code change                                      |
| Combined helper t1 leads 0.22%/0.68% below 1% margin, t4 regresses 5-6% | Reject and revert prototype; keep 0100 source and suite receipts |
| Inlining semi gather body still t4 +5.36% slower, t1 -1.02%             | Do not keep dead helper/field; document as diagnostic round      |

## Remaining Unknowns

- Why the combined AVX-512 helper regresses at four threads (frequency,
  call/symbol overhead, or parallel bandwidth) is unresolved; an AVX2 or
  per-thread-shape helper could be revisited if it clears 1% on both legs.
- Single-thread merge position chain and match batching remain the next
  non-skip targets; AVX2-only hosts still use scalar semi fallback.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
