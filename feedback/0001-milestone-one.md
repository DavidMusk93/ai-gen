---
id: "0001"
title: "Milestone one: TPC-H Q1 from a plan, 12.24 ns/row, 6.2x DuckDB on SF0.1"
status: done
priority: P1
area: [codegen, plan, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "A plan compiles to a kernel that matches the oracle and DuckDB exactly, and beats DuckDB on the same rows on this host"
compat: "First milestone. Plan surface, dataset format and kernel ABI are frozen for this shape; later plans extend the enums, not the semantics."
---

## Summary

Q1 is the first plan the generator has to earn.

It has a predicate on an `i32` date column, two `i8` group keys with
declared domains 3 and 2, and eight aggregates -- two of them expression
trees (`price*(1-discount)` and `price*(1-discount)*(1+tax)`).

The generated kernel matches the plain-C oracle and DuckDB slot by slot on
600,572 rows, and costs 12.24 ns/row (7.35 ms) against DuckDB 1.1.3's 75.97 ns/row
(45.62 ms) on the same host, both excluding file parsing.

| Engine                          | median   | ns/row | groups | exactness                |
| ------------------------------- | -------: | -----: | -----: | ------------------------ |
| generated kernel, `opt_level=3` | 7.35 ms  | 12.24  | 4      | equals oracle and DuckDB |
| generated kernel, `opt_level=0` | 7.96 ms  | 13.25  | 4      | same                     |
| DuckDB 1.1.3, in-memory table   | 45.62 ms | 75.97  | 4      | baseline                 |

## Why the kernel is allowed to win

| Difference   | Kernel                                        | DuckDB                                 |
| ------------ | --------------------------------------------- | -------------------------------------- |
| group domain | closed: 3 x 2 = 6 slots known at compile time | open: hash table built at run time     |
| group lookup | `code0 + 3*code1`, two compares per row       | hash of two VARCHAR vectors            |
| accumulator  | 48-byte block, L1 resident, no probing        | hash table with per-group state        |
| input        | mmap'd arrays, no decode                      | own vectors, loaded from Parquet first |
| generality   | this plan only                                | any SQL                                |

The 6.2x is a statement about *this plan on this data*, not a claim that a
generator beats a database engine. The moment the group domain is unknown at
compile time, the kernel needs a hash table and the advantage narrows.

## The bug this milestone found

The generated filter address was computed with an element-index GEP on a
typed column, so the `i32` date column was read at byte offset `i` instead
of `4*i`.

The kernel then passed ~38% of rows in a way that looked plausible: four
groups, no crash, steady sums. The oracle comparison caught it immediately
because counts are compared exactly, before any timing is printed.

Lesson, recorded because the shape recurs: **a generator's addressing bug does not
look like a bug, it looks like a slightly different query.** The oracle has to be
exact and has to run first.

## Architecture / Flow

```text
plan (data)
   |
   v
[validate: columns, domains, capacity, i32 threshold, expression nodes]
   |
   +--> [reference aggregator] -------------> oracle result
   |
   v
[codegen: LLVM-C module, offsets from offsetof(aigen_kernel_io)]
   |
   v
[jitkit: verify -> opt -> emit -> map] --> kernel pointer
   |
   v
[run once] --must equal oracle--> [run K times] --> JSON metrics
```

## Code targets

| Path                        | Role                                            |
| --------------------------- | ----------------------------------------------- |
| `include/aigen.h`           | plan, dataset, result, oracle declarations      |
| `include/aigen_kernel.h`    | the generated kernel's ABI (`aigen_kernel_io`)  |
| `src/aigen_data.c`          | mmap loader and descriptor validation           |
| `src/aigen_plan.c`          | validation, group indexing, oracle, digest      |
| `src/aigen_codegen.c`       | LLVM-C module emission                          |
| `src/aigen_bench.c`         | Q1 plan, oracle check, timing, JSON             |
| `scripts/export_tpch.py`    | TPC-H export (DuckDB, development tool)         |
| `scripts/compare_duckdb.py` | slot-by-slot cross-engine comparison and timing |
| `tests/test_plan.c`         | plan/oracle gates, also the Fil-C target        |

## Verification gates

| Gate         | Command                         | Proves                                           |
| ------------ | ------------------------------- | ------------------------------------------------ |
| plan/oracle  | `make test`                     | domains, refusals, reference aggregation, digest |
| Fil-C        | `make test-filc`                | validator, plan and oracle under Fil-C 0.686     |
| ASan/UBSan   | `make test-asan`                | generator and harness memory safety              |
| exactness    | `./build/aigen_bench <dataset>` | kernel equals oracle or exits non-zero           |
| cross-engine | `scripts/compare_duckdb.py`     | kernel equals DuckDB on every group and slot     |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                                          |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | The plan is C data, not text. A plan that cannot be expressed as the struct cannot be compiled, which keeps the generator free of a parser and the refusals in one place.                                                                                         |
| 2026-12-16 | Group keys carry their domain (`values`, `value_count`) instead of a 256-way byte scatter. A declared domain turns a hash aggregate into an index computation and is the main reason the kernel wins.                                                             |
| 2026-12-16 | Counts are compared exactly and sums with a 1e-9 relative tolerance: the optimizer may reassociate floating-point additions at O2/O3, but a wrong row must not hide behind a tolerance.                                                                           |
| 2026-12-16 | The harness prints the oracle comparison before any timer starts: a benchmark of a wrong kernel is not a measurement.                                                                                                                                             |
| 2026-12-16 | Both sides time only the query: the kernel mmaps, DuckDB materialises a table from Parquet first. The comparison script prints that boundary with the numbers instead of leaving it implicit.                                                                     |
| 2026-12-16 | `opt_level` is exposed and swept (13.25 ns/row at O0, 12.24 at O3): the generator writes IR, the lane decides machine code, and the receipt records which pipeline produced it.                                                                                   |
| 2026-12-16 | Next: vectorize the row loop. At 12.24 ns/row and 46 bytes of input per row the kernel runs at ~3.8 GB/s, well under this CPU's single-core bandwidth, so the remaining cost is instruction-bound (scalar loads, dependent address arithmetic), not memory-bound. |
