---
id: "0087"
title: "Join shape sweep and latency model: instruction cuts off the position chain do not move cycles"
status: done
priority: P1
area: [join, model, perf, measurement]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Map where the sorted-merge assumptions hold and break across build/probe selectivity, and establish whether local instruction reductions can still move Q3 cycles"
compat: "Diagnostic model and rejected candidates only. Kernel source, grid protocol, dense no-clear contract and suite receipts are unchanged; no candidate is promoted without a paired 1% grid."
---

# Join shape sweep and latency model

## Summary

The previous rounds left Q3 at a local plateau: SF1 single-thread kernel is
about 13.5 ms, the promoted blockpass arm has skip 41.9%, fused predicate
20.5%, flush 12.6%, init/record 8.0% and build mask 5.0% of cycle

samples, and several local branch/init/cache candidates failed. This round
measured the shape surface first instead of another micro-transformation.

Using the kernel-only attribution harness on SF1 with the promoted blockpass
flags (clean main, capacity 2M, pinned core 8, 8 loops, median of three),
the build cutoff `o_orderdate < B` and probe cutoff

`l_shipdate > P` were swept over six points each. Baseline Q3 is
`B = P = 9203`.

| B \ P (ms) | 8337   | 8699   | 9203   | 9901   | 10261  | 10560  |
| ---------: | -----: | -----: | -----: | -----: | -----: | -----: |
| 8276       | 8.996  | 7.236  | 7.189  | 7.225  | 7.225  | 7.225  |
| 8639       | 16.428 | 11.006 | 9.347  | 9.317  | 9.346  | 9.296  |
| 9203       | 22.461 | 22.908 | 14.767 | 11.591 | 11.621 | 11.595 |
| 9840       | 29.832 | 30.783 | 28.687 | 16.025 | 14.590 | 14.564 |
| 10200      | 34.496 | 35.313 | 35.523 | 24.544 | 18.013 | 16.512 |
| 10400      | 37.423 | 37.794 | 38.552 | 28.951 | 22.848 | 17.653 |

The table exposes three distinct regimes rather than one smooth curve:

- With a loose probe predicate (`P >= 9901`), matched rows almost never pass:
  baseline has 151,291 passing rows out of 2,908,202 matched rows (5.2%),
  because lineitem shipdate and orderdate are correlated through orderkey.
  In this regime time grows by about 8 ns per build group (726,663 groups at
  B=9203, 11.6 ms) plus a fixed probe-scan floor near 5.9 ms for 6.0M probe
  rows. Perf slopes confirm 34.7M cycles, 56.6M instructions, 6.62M branches,
  1.66M L1 misses and 12.6k LLC misses at baseline.
- With a loose probe cutoff (`P = 8337`, about 90% of matched rows pass), the
  pass/flush path dominates: at B=9203 the kernel goes from 11.6 ms with no
  pass rows to 22.5 ms, a 10.9 ms flush cost for about 2.6M aggregated rows
  (about 4.2 ns/row). The block-pass buffer is tuned for sparse pass groups
  (57,228 of 726,663 groups have any pass row), and this is where its
  assumption breaks.
- With a loose build cutoff (`B = 10400`, about 1.47M groups), per-group skip,
  init and record costs dominate: 17.7 ms with no pass rows and 38.5 ms at
  `P = 9203`. With a selective build (`B = 8276`, about 150k groups), the
  fixed probe scan dominates at 7.2 ms even when the probe passes 90%.

## Candidate tests

Two code candidates and one C-model prototype followed the sweep. All were
measured on the same clean-main SF1 diagnostic (alternating paired runs,
pinned core 16) and rejected before any 21-round grid:

| Candidate                                                                                                                                                 | Measurement                                                                                                                                                                                      | Decision                                                                                                                                                       |
| --------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Buffered flush registers: load group sum once, accumulate `fadd` across pass bits, store once; `count += popcount(mask)` once per buffer entry            | Exact on 22 sorted gate cases; L1 loads -11.5%, instructions -3.4%; cycles +0.68% and paired median +0.03% (13.89 ms); no-pass shape regressed +2.9% from hot-loop spills moved by the allocator | reject: x86 folds the old load-add into one instruction, OoO overlaps independent flush entries, and the register-pressure change costs more in the group loop |
| Fused fast-path mask algebra: replace min/shift known-mask with `expected = 0xFF >> max(0, advance - 8)` and compare the 8-bit equality mask              | Exact on 22 sorted gate cases; instructions -3.85% (56.6M to 54.4M), branches unchanged; cycles +0.5% and paired median -0.21%                                                                   | reject: sub-margin and cycles do not follow instruction count                                                                                                  |
| Probe-block cached merge prototype: keep a 16-row aligned probe key vector cached across consecutive build groups to remove the per-group key-vector load | SF1 17.03 ms vs 13.89 ms diagnostic (+22.6%); 726,663 groups and 151,291 joined rows exact                                                                                                       | reject at prototype stage: aligned-block management and boundary continuation cost more than the saved load latency                                            |

The common result is more useful than either number: the Q3 kernel is
loop-carried latency bound on the merge position chain
`p -> probe key load/compare -> ctz advance -> run length -> next p`, plus

pipelined probe/aggregate column work. Removing 2M instructions from the
predicate mask did not lower cycles because those instructions are off the
position chain and the front end has slack.

At the same time, the flush candidate showed that instruction and load
reductions inside the pass path are overlapped by out-of-order execution
unless they shorten the group dependency or memory latency.

## Architecture / Flow

```text
graph: flat
[sweep B x P on blockpass kernel]
   |-- loose P (>=9901): sparse pass, fixed scan + ~8ns/group, latency bound on merge position
   |-- loose P (8337): pass/flush dominates, ~4.2ns/pass row
   |-- loose B (10400): per-group skip/init/record dominates
   '-- selective B (8276): fixed probe scan floor ~5.9ms
                         |
[candidates: flush register accumulation | fused mask algebra | cached probe block]
                         |
[all rejected: exact but sub-margin/regressed; position-chain latency is the limiter]
                         |
[next: change the shape or shorten/parallelize the position chain]
```

## Decision log

| Observation                                                                                  | Decision                                                                                                |
| -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------- |
| Q3 has only 5.2% matched-row pass rate because orderdate/shipdate correlate through orderkey | Do not tune Q3 against a generic 50/50 filter assumption; add high-pass shapes explicitly to test flush |
| Flush cost reaches 10.9 ms at `P=8337` while sparse Q3 flush is 12.6% of cycles              | Treat high-pass flush as the next structural shape break, not as a Q3 baseline win                      |
| Flush register accumulation cut loads 11.5% and instructions 3.4% but not cycles             | Reject; stop adding instruction-only work in the pass loop                                              |
| Fused mask algebra cut instructions 3.85% with cycles +0.5%                                  | Reject; confirm the loop-carried position chain and memory schedule bound cycles                        |
| Cached probe-block prototype was 22.6% slower despite fewer key loads                        | Reject; keep probe-driven merge out of codegen unless a vectorized boundary path is modelled first      |
| No promoted source change this round                                                         | Source digest and suite receipts remain as in 0085; no grid rerun needed                                |

## Remaining Unknowns

- How to shorten the loop-carried merge position chain without adding block
  management overhead: the plausible levers are independent probe lookahead
  for the next build keys, or changing the execution shape instead of local
  cost trimming.
- The shape surface is still two-table Q3 on one host; the honest coverage
  boundary remains Q3 without the customer `mktsegment` semi-join and only 3
  of 22 TPC-H queries. A multi-table or full-Q3 scenario would exercise plan
  and execution assumptions that this sweep cannot see.
