---
id: "0010"
title: "A second operator stage: block-local accumulation beats scalar, loses to vec4"
status: done
priority: P2
area: [codegen, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Test whether reducing how often the global accumulator is touched pays more than touching it with one vector operation"
compat: "Adds AIGEN_STRATEGY_LOCAL_PARTIAL; no ABI change beyond the block metadata already added in 0009."
---

## Summary

The cost split has said for four rounds that accumulation is 64-66% of the
plan. Two levers can attack it: touch the table less often, or touch it with
fewer operations. `vec4` did the second (22%).

This round does the first: a block-local accumulator, merged once per block.

| Strategy (`q1_noavg`, SF1 6,001,215 rows) | median   | ns/row | vs scalar      |
| ----------------------------------------- | -------: | -----: | -------------: |
| `scalar`                                  | 71.27 ms | 11.88  | --             |
| `local_partial`                           | 62.45 ms | 10.41  | **12% faster** |
| `vec4`                                    | 54.40 ms | 9.07   | 24% faster     |

**The stage works and is not the winner.** Touching the global table
`rows/1024` times instead of `rows` times buys 12%; replacing four scalar
RMWs with one vector RMW buys 24%.

The two levers compose, so the next candidate is `local_partial_vec4` -- and
the point of this note is that the loop found that without anyone asserting
which lever "should" matter more.

## What the kernel emits

```text
for each block:
    clear the local accumulator       (capacity x 8 doubles, alloca, L1)
    for each row in the block:
        predicates -> group -> accumulate into the local block
    merge local into the global table (unrolled at generation time)
count groups
```

The clear is a store loop that LLVM lowers to a `memset` call at O2, which
the lane then has to resolve -- so the harness publishes `memset` and
`memcpy` alongside the other host symbols.

That is the lane's symbol-surface rule working as designed, not an exception
to it.

## r17: the full grid on SF1

62 candidates (8 plans x up to 5 strategies x 2 optimization levels), 9 rounds:
52 eligible, 4 unstable, 4 rejected, 2 diagnostic; **7 of 8 plans resolved**.

| Plan              | Winner         | Lead over next strategy |
| ----------------- | -------------- | ----------------------: |
| `q1`              | `vec4/O3`      | 22.86%                  |
| `q1x`             | `vec4/O2`      | 19.92%                  |
| `q1_noavg`        | `vec4/O2`      | 15.64%                  |
| `q6`              | `prefilter/O3` | 37.90%                  |
| `q1x_open`        | `hash_vec4/O2` | 23.74%                  |
| `q6_wide`         | `pipelined/O3` | 14.08%                  |
| `q6_wide_noprune` | `prefilter/O3` | 10.02%                  |
| `q1_date`         | `vec4/O2`      | 2.62% (inside margin)   |

`local_partial` did not win a single plan. Recorded as measured, not deleted: it
is the reference implementation of "touch less often", which is exactly what the
next candidate composes with `vec4`.

## Code targets

| Path                                         | Role                                                                                |
| -------------------------------------------- | ----------------------------------------------------------------------------------- |
| `src/aigen_codegen.c`                        | `emit_loop_local_partial`, `emit_local_clear`, `emit_local_merge`, `emit_row_local` |
| `include/aigen.h`                            | `AIGEN_STRATEGY_LOCAL_PARTIAL`                                                      |
| `src/aigen_bench.c`, `src/aigen_autobench.c` | publish `memset`/`memcpy` (generated code lowers block clears to them)              |
| `docs/receipts/autobench-r17.json`           | the grid                                                                            |

## Verification gates

| Gate                           | Proves                                                                                            |
| ------------------------------ | ------------------------------------------------------------------------------------------------- |
| `make test` / `make test-filc` | plan validation and the oracle                                                                    |
| exactness                      | `local_partial` reproduces the oracle digest on SF1 (`db77fc1b00c55ba9`, same as scalar and vec4) |
| r17                            | 7 of 8 plans resolved; the unresolved one is inside the margin, not broken                        |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                                                                                                                                                        |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Implement "touch the table less often" rather than another vector width, because the split said the *traffic* is the term and only one lever had been tried.                                                                                                                                                                                                                    |
| 2026-12-16 | Publish `memset`/`memcpy` in the harness instead of disabling LLVM's idiom recognition: the lane's rule is that generated code may only reach published symbols, and this is what publishing looks like.                                                                                                                                                                        |
| 2026-12-16 | Keep `local_partial` even though it won nothing: the next candidate composes it with `vec4`, and a rejected mechanism is a conditional statement about this plan shape.                                                                                                                                                                                                         |
| 2026-12-16 | The multi-table (join) pipeline is designed but deferred: a hash-join kernel needs a two-input ABI, a caller-owned table of millions of entries, and a top-k stage. Shipping it half-tested would have broken the "every commit builds and passes its gates" discipline this repo has kept. It is named as a gap so the next round starts from the plan, not from a blank page. |
