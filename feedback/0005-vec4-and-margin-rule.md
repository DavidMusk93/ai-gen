---
id: "0005"
title: "vec4: the cost split named the bottleneck, the candidate that attacked it won by 20%"
status: done
priority: P1
area: [codegen, plan, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "A measured 20-22% win over the previous best, chosen by a cost split rather than by intuition, and a margin rule that no longer lets two variants of one option mask it"
compat: "Adds AIGEN_STRATEGY_PIPELINED and AIGEN_STRATEGY_VEC4; auto-bench picks the runner-up from a different (plan, strategy) family."
---

## Summary

feedback/0004 measured that accumulation is 64-66% of the plan and wrote down two
candidates. Both were implemented and measured:

| Candidate   | Idea                                                                                                                         | Verdict                                                                                                                               |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| `pipelined` | two accumulator blocks alternating by row parity, merged at the end                                                          | rejected: +25% at SF0.1, +20% at SF1; the parity arithmetic and doubled footprint cost more than the broken store-to-load chain saves |
| `vec4`      | pack the first four aggregate values into one `<4 x double>` and update `sums[slot][0..3]` with one unaligned load/add/store | **winner: 22.1% faster than scalar at SF0.1, 20.9% at SF1**                                                                           |

| Round                        | Candidates                                                                      | Decision                                                                  |
| ---------------------------- | ------------------------------------------------------------------------------: | ------------------------------------------------------------------------- |
| r7 (SF0.1)                   | 20 = {q1, q1x, q1_noavg} x {scalar, pipelined, prefilter} x {O2, O3} + 2 probes | `q1_noavg/scalar/O3` 6.21 ms wins by 3.40%; pipelined +25%                |
| r8 (SF0.1, with vec4)        | 26                                                                              | `q1_noavg/vec4` 5.12 ms; the top two are vec4/O2 and vec4/O3, 0.41% apart |
| r9 (15 rounds, 3 candidates) | vec4 O2/O3 + scalar O3                                                          | **winner `q1_noavg/vec4/O3` 5.22 ms, 22.14% ahead of scalar**             |
| SF1 (7 rounds)               | vec4 O2/O3, scalar O3, probe                                                    | same decision at 6,001,215 rows: vec4/O3 52.00 ms, 20.88% ahead           |

Cross-engine, same host, both sides excluding file parsing, zero mismatches:

| Scale           | ai-gen (`vec4`, O3)           | DuckDB 1.1.3 | speedup  |
| --------------- | ----------------------------: | -----------: | -------: |
| SF0.1 (600,572) | 5.11 ms (8.51 ns/row)         | 34.6-38.8 ms | 6.8-7.6x |
| SF1 (6,001,215) | 52.0-58.9 ms (8.7-9.8 ns/row) | 182-225 ms   | 3.4-4.1x |

One SF1 run measured 109 ms while the host had 367 MB of memory free and swap in
use; the same binary measured 52-59 ms in four other runs. Recorded rather than
averaged away: a benchmark on a shared 4 vCPU host needs its outliers named.

## Why vec4 works and pipelined does not

```text
scalar:   sums[s][0..4] += {v0, v1, v2, v3, v4}   5 loads, 5 fadds, 5 stores
vec4:     sums[s][0..3] += <v0,v1,v2,v3>          1 load, 1 fadd, 1 store
          sums[s][4]    += v4                     1 load, 1 fadd, 1 store
          (+ 4 insert-element register ops)
```

The four accumulator slots of a group are adjacent in memory, so the row's four
values can be merged with one memory round trip. That cuts the dominant traffic,
which is exactly what the cost split said to attack.

`pipelined` attacked a different hypothesis -- that consecutive rows sharing
a group serialise through store-to-load forwarding -- and lost: the extra
parity arithmetic is per row, the footprint doubles, and the chain

it breaks was not the binding constraint. Both results are kept; the
rejected one tells the next agent that forwarding latency is not the
bottleneck here.

## A margin rule this round had to fix

r8 reported "no winner": the two fastest candidates were `vec4/O2` and `vec4/O3`,
0.41% apart, so the margin check compared two variants of the *same* option and
ignored that the option itself was 20% ahead of everything else.

| Rule                                           | Detail                                                     |
| ---------------------------------------------- | ---------------------------------------------------------- |
| The runner-up must be a different option       | its `(plan, strategy)` pair must differ from the winner's  |
| Optimization level is a setting, not an option | two opt levels of one strategy never form the runner-up    |
| The tiebreak still applies inside an option    | O2 vs O3 inside `vec4` is broken by compile CPU, as before |

Without this, the loop would have declared a tie in the round where it found its
largest win -- a harness bug that hides exactly the result it exists to report.

## What the split says now

| Component             | SF0.1 before | SF0.1 after vec4  | SF1 after vec4 |
| --------------------- | -----------: | ----------------: | -------------: |
| scan + filter + group | 4.04 ns/row  | 3.85 ns/row       | 4.19 ns/row    |
| accumulation          | 7.84 ns/row  | 7.27 ns/row (r8)  | 4.48 ns/row    |
| full plan             | 11.88 ns/row | 11.12 ns/row (r8) | 8.67 ns/row    |

The SF1 split was measured with `vec4` in place, so the accumulation share
drops from 65% to 52%: the lever worked, and the remaining cost is now split
more evenly between scanning and accumulating.

The next gap is the same lever applied to the wider plan: `vec8_accumulate`
(two vector updates per row for the eight-aggregate `q1`).

## Verification gates

| Gate                           | Proves                                                                   |
| ------------------------------ | ------------------------------------------------------------------------ |
| `make test` / `make test-filc` | plan validation, result comparison, both toolchains                      |
| r8 / r9 exactness              | vec4 reproduces the oracle digest exactly (same per-lane addition order) |
| r9 margin                      | 22.14% lead over the next different option, 15 rounds, relMAD 0.021      |
| SF1                            | the ordering and the magnitude hold at ten times the rows                |
| cross-engine                   | zero mismatches against DuckDB on every group and slot, both scales      |

## Decision log

| Date       | Decision                                                                                                                                                                             |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-16 | Implement both candidates the split named instead of picking the promising one; the rejected one is what rules out the forwarding-latency hypothesis.                                |
| 2026-12-16 | `vec4` uses unaligned load/store: `sums` starts at a 24-byte offset inside the ABI struct, so 32-byte alignment is not available without changing the layout. Measured, not assumed. |
| 2026-12-16 | Fix the runner-up rule rather than the margin value: the margin was right, the comparison set was wrong.                                                                             |
| 2026-12-16 | Report the 109 ms outlier with the memory state instead of silently taking the median of a quiet minute.                                                                             |
| 2026-12-16 | Next: `vec8_accumulate` for the eight-aggregate plan, and a re-run of the split to see whether scanning or accumulating dominates after it.                                          |
