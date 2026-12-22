---
id: "0016"
title: "Process correction: the join work left the loop, and the gap is structural, not a chain"
status: accepted
priority: P0
area: [process, measurement, join]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Put the join back under the auto-bench/auto-plan discipline and name the structural lever instead of hunting micro-candidates"
compat: "No behaviour change. Records a process failure, the evidence for it, and the rule that prevents it."
---

## What went wrong

Three rounds of join work (0012-0015) were run outside the loop this project was
built around:

| Rule in AGENTS.md                                              | What I actually did                                                                                        |
| -------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| decisions come from `aigen_autobench` + `scripts/auto_plan.py` | I hand-picked bloom filter, then prefetch, then prefetch depth, and declared verdicts from single-arm runs |
| paired rounds, relMAD gate, margin                             | I timed one arm 3-5 times and compared medians across different runs on a loaded host                      |
| one variable at a time                                         | I changed the hash, the phase split, and the comparison code in the same commit                            |
| receipts are the evidence                                      | some numbers live only in the transcript; the same binary measured 127 ms and 311 ms in one session        |

The measured spread is the proof: at SF1 the same kernel produced 127, 143,
150, 157, 163, 175 and 311 ms across runs today. Any "X% faster" claim from
that data is noise dressed as a result.

The loop exists to reject exactly this, and I bypassed it because the join
had no candidate grid yet.

## What the numbers said anyway (with the caveat above)

| Candidate                 | Verdict         | Evidence                                                          |
| ------------------------- | --------------- | ----------------------------------------------------------------- |
| runtime filter (bloom)    | loses           | rejects 51% of probe rows, still +1.9% at SF1 in the quietest run |
| prefetch, 1 row lookahead | scale-dependent | +10% at SF0.1, -7.5% at SF1                                       |
| prefetch, distance 4-16   | loses           | SF0.1 11.7 -> 12.1 -> 14.4 -> 17.7 ms as distance grows           |

All three attack latency of a chain that is already ~1 step. That is the definition
of a local optimisation: they were aimed by a cost split that is correct and yet
irrelevant, because the kernel's problem is not the chain.

## The structural gap

DuckDB answers this query in 130 ms; the generated kernel answers it in ~150
ms on one core.

Per core we are competitive; DuckDB is not faster because its hash table is
cleverer, it is faster because it runs the probe side **in parallel** and
processes rows in **vectors**, not one at a time.

| Lever                         | Ours today          | DuckDB                               | Class      |
| ----------------------------- | ------------------- | ------------------------------------ | ---------- |
| parallel probe                | 1 thread            | N threads (morsel-driven)            | structural |
| batched/vector probe          | 1 row per iteration | vector of ~2048                      | structural |
| partitioned build             | one 52 MB table     | per-thread partitions that fit cache | structural |
| chain length, prefetch, bloom | tuned and measured  | also tuned                           | local      |

No amount of the fourth row closes a gap that is made of the first three.

The next candidate is a **parallel partitioned join**: partition by key
hash, one table per thread (each small enough for cache), probe in parallel,
merge by partition.

That belongs in the plan space as `parallel_degree`, and the auto-bench
decides it like any other candidate -- including the possibility that on 4
shared vCPUs it does not pay.

## The rules this note adds

| Rule                                       | Detail                                                                                                                                                                 |
| ------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| No join number without the paired protocol | the join bench must be a candidate grid feeding `auto_plan.py`; single-arm timing is for debugging only and cannot appear in a decision                                |
| One variable per round                     | a round may change the hash *or* the phases *or* the comparison, never two                                                                                             |
| A quiet host or no verdict                 | if the same binary spans 2x across runs, the receipt says `unstable` and the round is retried, not reported                                                            |
| Structural before local                    | when a mature engine beats us, the first question is which execution dimension we are missing (parallelism, vector width, partitioning), not which instruction is slow |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                        |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Stop adding join micro-candidates. Nothing else ships on the join until the candidate grid exists and the next round is chosen by `auto_plan.py`.                                                                                               |
| 2026-12-17 | Next candidate: parallel partitioned join (`parallel_degree` in the plan), with the per-thread table sized so each partition fits in cache. It is structural and therefore the only class of change that can plausibly match a parallel engine. |
| 2026-12-17 | The measured local results stay in the repo. A rejected optimisation with a number is knowledge; deleting it because it embarrassed the process would be worse.                                                                                 |
