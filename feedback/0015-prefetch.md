---
id: "0015"
title: "Prefetch is scale-dependent: 10% faster at SF0.1, 7.5% slower at SF1"
status: done
priority: P2
area: [join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Test the latency lever the cost split pointed at, at two scales, and keep it only where it pays"
compat: "Adds a prefetch flag to the join plan and the harness; default off at SF1."
---

## Summary

feedback/0013 measured probe as two thirds of the join and attributed it to
memory latency (chains ~1.4 steps at SF1).

The cheapest lever for latency is a software prefetch of the next probe
row's slot, which the kernel can compute one iteration early. It is
implemented, and the sign depends on the scale:

| Scale                             | prefetch off | prefetch on | effect         |
| --------------------------------- | -----------: | ----------: | -------------: |
| SF0.1 (72,619 groups, table 2^18) | 25.7 ms      | **23.1 ms** | **10% faster** |
| SF1 (726,663 groups, table 2^20)  | 162.9 ms     | 175.1 ms    | 7.5% slower    |

Exactness holds in both cases (0 mismatched groups).

## Why the sign flips

| Scale | What one iteration of lookahead covers                                                                                                                                                                                |
| ----- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| SF0.1 | the whole table is small enough that the prefetched line arrives before the chain needs it, so the miss disappears                                                                                                    |
| SF1   | the chain is 1.4 steps on average but the working set is 52 MB, so one iteration of lookahead does not cover the latency; the two extra prefetch instructions and the extra key load per row cost more than they hide |

One iteration of lookahead is a *shallow* pipeline. Covering a memory-bound probe
needs several independent probes in flight, which is the batched-probe candidate,
not a single prefetch.

## Default

Off, because SF1 is the scale this project is aiming at, and the code records the
two numbers next to the flag so a reader at SF0.1 can turn it on knowingly.

## Verification gates

| Gate                                              | Proves                                              |
| ------------------------------------------------- | --------------------------------------------------- |
| exactness                                         | 0 mismatched groups with prefetch on at both scales |
| `make test` / `make test-lane` / `make test-filc` | join validation and reference, both toolchains      |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                                         |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Declare `llvm.prefetch.p0i8` by name instead of using LLVMGetIntrinsicDeclaration: LLVM 14 mangles the pointer parameter into the symbol and rejects the four-parameter spelling.                                                                                |
| 2026-12-17 | Measure both scales before choosing a default: a single-scale result would have made this either "prefetch works" or "prefetch is useless", and both would have been wrong.                                                                                      |
| 2026-12-17 | Keep the flag, default off, with the scale attached to the number.                                                                                                                                                                                               |
| 2026-12-17 | The next candidate has to create memory-level parallelism (batch 8-16 probe rows, resolve their chains together), because that is what the SF1 number says is missing; deeper prefetch distance is the cheap version of the same idea and should be tried first. |
