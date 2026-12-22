---
id: "0012"
title: "The join kernel exists and is exact; at SF1 it still loses to DuckDB by 15%"
status: done
priority: P1
area: [codegen, join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Generate the two-input kernel the reference pipeline defined, gate it against both the reference and DuckDB, and find out where the single-table advantage stops transferring"
compat: "Adds src/aigen_join_codegen.c; aigen_join_bench now runs both arms and reports reference and kernel numbers separately."
---

## Summary

The join ABI from feedback/0011 now has a generated kernel: build loop,
probe loop emitted twice (insert vs accumulate), aggregate, group count.

It is exact against the reference on every group at both scales, and it is
substantially faster than the reference -- but at SF1 it **loses to
DuckDB**.

| Scale | Arm                  | median        | groups  | exactness                                   |
| ----- | -------------------- | ------------: | ------: | ------------------------------------------- |
| SF0.1 | reference            | 51.04 ms      | 72,619  | baseline                                    |
| SF0.1 | **generated kernel** | **19.39 ms**  | 72,619  | identical (0 mismatched groups)             |
| SF1   | reference            | 275.91 ms     | 726,663 | baseline                                    |
| SF1   | **generated kernel** | **150.25 ms** | 726,663 | identical (0 mismatched groups)             |
| SF1   | DuckDB 1.1.3         | **130.06 ms** | --      | **answer identical, 1.155x faster than us** |

So: the kernel is 2.63x faster than our own reference at SF0.1 and 1.84x at SF1, and
DuckDB still beats it at SF1 by 15%. The plan-level claim that has held for every
single-table plan does not automatically transfer to a two-input pipeline.

## Why it loses at SF1 and not at SF0.1

| Candidate cause             | Evidence                                                                                                                                                   |
| --------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| probe chain length          | keys are dense order keys and the slot is `key & (capacity-1)`, so a load factor of 0.69 produces long linear-probe runs; at SF0.1 the load factor is 0.28 |
| one row per probe iteration | the probe loop is scalar: one key load, one table load, one compare, one accumulate; DuckDB's probe processes vectors                                      |
| table footprint             | 726k groups x (key + 4 doubles + count + carried) leaves L2; each probe is a cache miss that the loop does not prefetch                                    |
| build side                  | 1.5M orders filtered to ~540k inserted; the kernel inserts one at a time with the same chain                                                               |

None of these is proven yet: the next round's job is a cost split for the
join (the single-table analogue was `probe_scan`), then a candidate that
attacks the dominant term -- most likely a multiply-shift hash to

shorten chains, then software prefetch of the next probe slot.

## The hang this round produced (and the fix)

The first SF1 attempt was launched with capacity 2^21 and the harness allocated six
capacity-sized arrays (~450 MB) on a host with ~1.4 GB available, and its exactness
check was O(groups x capacity): it went into swap and had to be killed.

| Fix                          | Detail                                                                       |
| ---------------------------- | ---------------------------------------------------------------------------- |
| compare by sorting           | densify both sides, sort by key, merge-compare: O(n log n), memory O(groups) |
| budget printed first         | `join: capacity=..., harness bytes~... MB` before allocating                 |
| capacity chosen for the data | 2^20 at SF1 (load factor ~0.69), not 2^21                                    |

## Code targets

| Path                        | Role                                                     |
| --------------------------- | -------------------------------------------------------- |
| `src/aigen_join_codegen.c`  | build/probe/aggregate/count emission, probe chain helper |
| `src/aigen_join_bench.c`    | both arms, sort-merge exactness, memory budget, JSON     |
| `scripts/compare_q3.py`     | DuckDB gate, now reporting the kernel arm                |
| `docs/receipts/q3-sf1.json` | the SF1 receipt, including the loss                      |

## Verification gates

| Gate                           | Proves                                                  |
| ------------------------------ | ------------------------------------------------------- |
| exactness vs reference         | 0 mismatched groups at SF0.1 (72,619) and SF1 (726,663) |
| answer vs DuckDB               | identical ten rows, key and value (`mismatches: []`)    |
| `make test` / `make test-filc` | join validation and the reference, both toolchains      |

## Decision log

| Date       | Decision                                                                                                                                                                                                                     |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Emit the probe chain as a helper called twice rather than writing two loops: the build and probe sides differ only in the found/empty continuations, and duplicating that chain by hand is where the earlier attempt failed. |
| 2026-12-17 | Keep `key & (capacity-1)` for the first kernel even though it produces poor chains for dense keys: changing the hash and the kernel at once would have made the first exactness failure ambiguous.                           |
| 2026-12-17 | Fix the harness before drawing conclusions from SF1: a run that dies in swap is not a measurement of anything.                                                                                                               |
| 2026-12-17 | Report the loss in the README's result table, not in a footnote. The single-table table above it says 4-7x; a reader who stops at the headline would believe the join result is the same.                                    |
| 2026-12-17 | Next: a join cost split (build vs probe vs chain length), a multiply-shift hash, and prefetch -- in that order, because the first two are cheap and the third needs the split to justify it.                                 |
