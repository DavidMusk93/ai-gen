---
id: "0078"
title: "8-lane vector match-run mask for sorted merge: -11.2%/-10.3% t1, -4.7%/-5.1% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Replace per-probe-row key and predicate branches in the sorted-merge match loop with explicit 8-lane vector equality/predicate masks, set-bit accumulation, and branchless run-length advance"
compat: "match_mask requires sorted_merge and i32 probe predicates; bench tries it during sorted-merge admission and falls back cleanly when validation rejects it. The sorted gate reset bug is fixed so all sorted-merge variants and a 12-row match run are exercised."
---

# Match-run mask compaction

## Summary

Feedback 0077 left sorted merge at 24.3 ms SF1 t1, with perf counters
showing ~1.7M branch misses and 20M branches per kernel; most misses come
from the variable-trip match loop exit at every group.

Q3 SF1 has 726,663 groups, 2.91M matched probe rows, 3.09M skipped rows, and
match run lengths uniformly distributed over 1..7; only 57,228 groups (7.9%)
have any predicate-passing row.

This round replaces the scalar match loop with a mask run:

- load 8 contiguous probe keys as `<8 x i32>`, compare to the build key, and
  bitcast the comparison result `<8 x i1>` to an 8-bit mask;
- compute the i32 probe-predicate mask with the same explicit vector compares;
- iterate only `pass_mask = eq_mask & pred_mask` set bits with `cttz`;
- advance the probe pointer by `cttz(~eq_mask)`, so a partial run ends without a
  per-row loop-exit branch; a full `0xFF` mask loops for runs longer than 8;
- the final partial vector block uses a bounded scalar tail path.

Paired 21-round grids (predeclared 1% margin, all arms exact and eligible):

| Scenario     | baseline ms | match-mask ms | vs baseline | relMAD baseline/fast | auto-plan                                                        |
| ------------ | ----------: | ------------: | ----------: | -------------------: | ---------------------------------------------------------------- |
| SF1 t1 cap1M | 24.181      | 21.473        | -11.20%     | 0.0045 / 0.0086      | carry `sorted_merge_buildmaskfast_matchmask_c32_hoist`           |
| SF2 t1 cap4M | 52.850      | 47.388        | -10.33%     | 0.0026 / 0.0030      | carry `sorted_merge_buildmaskfast_matchmask_c32_hoist`           |
| SF1 t4 cap2M | 9.427       | 8.987         | -4.67%      | 0.0143 / 0.0196      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_c32_hoist` |
| SF2 t4 cap4M | 19.266      | 18.275        | -5.14%      | 0.0059 / 0.0043      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_c32_hoist` |

All arms stayed exact and eligible with relMAD <= 0.0196. Generated object bytes
grow from 2904 to 3680 at single-thread (and 3000 to 3776 parallel4) because of
the vector compare and fallback paths; the faster runtime pays for the size.

## Gate defect fixed

While adding validation for `match_mask`, the sorted gate exposed a latent
test defect: `g_sorted_merge_gate` was reset after the parallel4 case, so
the clean, build-mask and fast build-mask cases after it were running

the hash path with unused flags.

The reset is now placed after all sorted cases, and the synthetic probe side
appends eight extra rows to the last kept order so one match run is 12 rows
long and exercises the `0xFF` continuation loop.

The gate now has nine real sorted-merge exact cases.

## Architecture / Flow

```text
graph: flat
[build group initialized; p after skip loop]
                         |
[8 lanes: vector probe-key equality mask | i32 predicate mask]
                         |
[pass_mask = eq_mask & pred_mask]
                         |
[pass_mask != 0? ctz bits; accumulate only passing rows]
                         |
[advance = ctz(~eq_mask); p += advance]
                         |
[eq_mask == 0xFF? loop next 8 lanes; else group done]
```

## Code targets

| Target                                            | Change                                                                                       |
| ------------------------------------------------- | -------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                            | `match_mask` plan flag                                                                       |
| `src/aigen_join.c`                                | Require matching i32 probe predicates when `match_mask` is set                               |
| `src/aigen_join_codegen.c`                        | `emit_aggregate_row`, `emit_match_block_mask` with `<8 x i32>` vector compares and pass loop |
| `src/aigen_join_bench.c`                          | Try `match_mask` in sorted-merge admission and fall back to clean/plain sorted merge         |
| `src/aigen_join_grid.c`                           | `match_mask` grid field and single-thread/parallel4 mask candidates                          |
| `tests/test_join_kernel.c`                        | Fix sorted flag reset; add 12-row run; gate extended to 9 exact sorted-merge cases           |
| `feedback/0078-match-run-mask.md`                 | This decision note                                                                           |
| `docs/receipts/join-architecture-2026-12-18/`     | `grid-matchmask-*.json` and `plan-matchmask-*.json`                                          |
| `docs/receipts/tpch-suite-match-mask-2026-12-18/` | Eight suite compare receipts, manifest and suite auto-plan                                   |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: nine cases exact, 1,501
  groups each, including a 12-row match run and both single-thread and
  parallel4 match-mask paths.
- Paired 21-round grids at SF1/SF2 t1 and t4: all arms exact/eligible, relMAD
  <= 0.0196, auto-plan carries the match-mask candidates at all four scenarios.
- Final eight-scenario suite (`docs/receipts/tpch-suite-match-mask-2026-12-18`):
  geometric-mean ratio 0.124441 (8.04x), eight wins, zero unresolved,
  `matches_tree: true`, worst ratio 0.315811; Q3 single-thread 22.243 ms SF1
  (0.315811) and 48.181 ms SF2 (0.311040), four-thread 8.586 ms SF1 (0.256705)
  and 17.996 ms SF2 (0.313385), all Q3 top-10 answers checked against DuckDB.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                                 | Decision                                                                                  |
| --------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Q3 match runs are uniformly 1..7 and only 7.9% of groups pass any predicate | Replace per-row match branches with 8-lane masks covering the whole run                   |
| Scalar auto-vectorized mask was +1.1% slower in smoke                       | Emit explicit `<8 x i32>` loads/compares and `<8 x i1>` to i8 bitcast (pcmpeqd/pmovmskb)  |
| Vector mask wins t1 -11.2%/-10.3% and t4 -4.7%/-5.1%                        | Promote `match_mask` in sorted-merge admission; keep fallbacks and grid arms              |
| Sorted gate reset bug hid clean/build-mask cases                            | Fix reset placement, add 12-row run and nine exact cases, and record the fix in this note |
