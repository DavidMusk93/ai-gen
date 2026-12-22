---
id: "0011"
title: "The join pipeline exists, matches DuckDB exactly, and has no generated kernel yet"
status: done
priority: P1
area: [plan, join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Put the multi-operator shape (join + filter + group + top-k) into the plan space with a reference implementation and a DuckDB gate, before generating code for it"
compat: "Adds aigen_join.h, the join plan/ABI, the reference join, the answer digest and aigen_join_bench. No generated kernel for joins yet."
---

## Summary

Every measurement in this repository so far scanned one table.

The shape a real query plan cares about -- join, filter, group, top-k -- is
now in the plan space as a **reference pipeline**: plan schema, validation,
the hash join itself, the answer digest, a harness, and a DuckDB

gate. What it does not have yet is a generated kernel.

TPC-H Q3 at SF0.1 (150,000 orders x 600,572 line items, order-date and ship-date
bounds, revenue grouped by order, top 10):

| Arm                       | median                           | groups | joined rows | exactness               |
| ------------------------- | -------------------------------: | -----: | ----------: | ----------------------- |
| ai-gen reference pipeline | 50.68 ms                         | 72,619 | 15,103      | **identical to DuckDB** |
| DuckDB 1.1.3              | 65.38 ms (42.9-85.7 across runs) | --     | --          | baseline                |

Zero mismatches on the ten rows that constitute the answer, key by key and
value by value.

The reference is 1.29x ahead of DuckDB on this host *without any code
generation* -- which says more about the query and the data than about the
architecture, and is exactly why the number is labelled with its arm.

## Why this is a stage and not the milestone

| Piece                                                       | State                 |
| ----------------------------------------------------------- | --------------------- |
| plan schema (two sides, carried columns, capacity)          | done, validated       |
| reference hash join + top-k digest                          | done, gated           |
| harness (JSON metrics, table clear inside the timed region) | done                  |
| DuckDB gate on the same rows                                | done, zero mismatches |
| **generated kernel for the join**                           | **not written**       |

The generated kernel needs the probe loop emitted twice (build inserts,
probe looks up), four blocks per loop, and a caller-owned table of millions
of entries.

Writing it half-tested would have broken this repository's rule that every
commit builds and passes its gates, so the ABI is fixed first and the
semantics are locked by the reference.

The next round generates against a gate that already exists.

## What the pipeline fixes for the generator

| ABI decision                                                       | Reason                                                                               |
| ------------------------------------------------------------------ | ------------------------------------------------------------------------------------ |
| table in caller memory, power-of-two capacity                      | a real group domain is 10^5-10^6 entries; the 64-slot ABI array cannot hold it       |
| `keys[i] == 0` means empty, keys are order keys (never 0 in TPC-H) | one word per slot, no tombstone                                                      |
| carried build columns stored per group                             | Q3 prints order date and shipping priority next to revenue                           |
| clear inside the timed region                                      | DuckDB allocates and clears per query too; excluding it would compare different work |
| top-k digest computed outside the kernel                           | sorting a million groups is not what the kernel is being measured for                |

## Code targets

| Path                         | Role                                                                                |
| ---------------------------- | ----------------------------------------------------------------------------------- |
| `include/aigen_join.h`       | join plan, io, layout, group/stat types, digest                                     |
| `src/aigen_join.c`           | validation, reference hash join, top-k digest                                       |
| `src/aigen_join_bench.c`     | Q3 plan, load, reference run, timing, JSON                                          |
| `tests/test_join.c`          | validation refusals and the reference over synthetic tables (also the Fil-C target) |
| `scripts/compare_q3.py`      | DuckDB comparison of the ten answer rows                                            |
| `docs/receipts/q3-sf01.json` | the receipt above                                                                   |

## Verification gates

| Gate             | Proves                                                                      |
| ---------------- | --------------------------------------------------------------------------- |
| `make test`      | join validation refusals; reference revenue per order on hand-computed data |
| `make test-filc` | the same join gate under Fil-C 0.686                                        |
| `compare_q3.py`  | identical answer to DuckDB, and both timings on the same rows               |

## Decision log

| Date       | Decision                                                                                                                                                                                                                     |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Fix the join ABI and its reference before generating code: the generator needs something to be wrong against, and the harness is cheaper to debug than emitted IR.                                                           |
| 2026-12-17 | Group by the joined build key only. TPC-H Q3 also prints order date and shipping priority, which are functionally dependent on the key, so carrying them per group is exact and avoids a composite key in the first version. |
| 2026-12-17 | Include the table clear in the timed region, and say so: DuckDB allocates per query, and a number that excludes the clear would be measuring a different workload.                                                           |
| 2026-12-17 | Label the arm in every number. "ai-gen is 1.29x faster" would be false; "the reference pipeline is 1.29x faster on this query and this host" is the claim the receipt supports.                                              |
