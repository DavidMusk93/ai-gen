---
id: "0025"
title: "cc is the measurement host again: the parallel verdict reproduces within noise"
status: done
priority: P2
area: [measurement, join]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Confirm the parallel result on the machine we develop on, so one host serves both gates and measurement"
compat: "No code change. Records the host decision and the numbers behind it."
---

## Summary

`rn` was used for one round because `cc` had been noisy and short of memory. With
`cc` back to 2 GB available and load 0.61, the same grid was rerun there:

| Candidate (SF1, 21 paired rounds, cc) | median        | relMAD    | verdict                       |
| ------------------------------------- | ------------: | --------: | ----------------------------- |
| baseline                              | 153.09 ms     | 0.045     | dominated                     |
| **parallel2**                         | **101.65 ms** | 0.099     | carried (1.51x over baseline) |
| parallel4                             | 85.40 ms      | **0.154** | **ineligible -- unstable**    |

Against rn's round (baseline 146.52, parallel2 86.94, parallel4 90.41):

| Host                 | parallel2 speedup | parallel4                        |
| -------------------- | ----------------: | -------------------------------- |
| rn (3 cores)         | 1.69x             | 1.62x, stable                    |
| cc (4 cores, shared) | 1.51x             | fastest median, but relMAD 0.154 |

The sign and the winner agree; the magnitude differs by 12% and `parallel4`
is unstable on cc because the machine has other services on the same cores.

That is the expected difference between a 3-core box running nothing else
and a 4-core box running a desktop.

Decision: **cc is the measurement host** again -- one host for gates and for
numbers, with `rn` kept as a cross-check. The rule that matters is not which host,
but that a receipt names the host and carries the relMAD (feedback/0019, 0018).

## Decision log

| Date       | Decision                                                                                                                                                 |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Measure on cc; keep rn as the cross-check. Two hosts that agree on the sign and differ by ~12% on the magnitude is a healthy check, not a contradiction. |
| 2026-12-17 | `parallel4` on cc stays ineligible rather than "fastest": relMAD 0.154 is exactly the number that says the shared cores make it unrankable.              |
| 2026-12-17 | Next capability round: batched probe (8-16 rows), gated by the model + kernel gates before it is measured, compared against `parallel2`.                 |
