# ai-gen

Plan-driven code generation for data-flow kernels, in C.

A plan says *what* the query is -- columns, predicate, group keys, aggregate
expressions. A generator turns the plan into an LLVM module. `jitkit` compiles the
module and hands back a function pointer. A harness checks the kernel against a
plain-C oracle and compares its cost with DuckDB on the same data.

The first milestone is TPC-H Q1 over lineitem: filter by ship date, group by
return flag and line status, eight aggregates including two expression trees.

```text
        plan (C data: columns, predicate, keys, exprs)
                     |
                     v
        +-----------------------------+
        | src/aigen_plan.c            |  validate + oracle      (Fil-C gated)
        | src/aigen_data.c            |  mmap'd dataset         (Fil-C gated)
        +--------------+--------------+
                       |
                       v
        +-----------------------------+
        | src/aigen_codegen.c         |  LLVM-C module, no C++
        +--------------+--------------+
                       |  LLVMModuleRef
                       v
        +-----------------------------+
        | jitkit lane                 |  verify, opt, emit, map, ledger
        +--------------+--------------+
                       |  kernel pointer
                       v
        +-----------------------------+
        | src/aigen_bench.c           |  oracle check, timing, JSON
        +-----------------------------+
```

## Result, milestone one

TPC-H SF0.1 (600,572 lineitem rows), Q1, same host, both sides excluding file
parsing from the timed region:

| Engine                        | median   | per row  | result                            |
| ----------------------------- | -------: | -------: | --------------------------------- |
| ai-gen generated kernel (O3)  | 7.35 ms  | 12.24 ns | matches oracle and DuckDB exactly |
| DuckDB 1.1.3, in-memory table | 45.62 ms | 75.97 ns | baseline                          |

That is **6.2x** on this host. Read the boundary before quoting it: DuckDB's
engine is general (hash aggregate over VARCHAR keys, vectorized, chunked), the
generated kernel knows there are two one-byte keys with domains 3 and 2, so it
groups by an index in a 48-byte accumulator block and never builds a hash table.
That is exactly the trade a plan-driven generator is supposed to make, and the
number is a property of *this plan on this data*, not of either engine in general.

Reproduce:

```bash
python3 scripts/export_tpch.py --scale 0.1 --out .tmp/tpch_sf01.aigen \
    --parquet .tmp/tpch_sf01.parquet
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit build/aigen_bench
python3 scripts/compare_duckdb.py --aigen .tmp/tpch_sf01.aigen \
    --parquet .tmp/tpch_sf01.parquet --bench ./build/aigen_bench
```

## Build

Pure C11. The only non-C dependency is the jitkit lane, which links `libLLVM-14`
through LLVM's C API.

```bash
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test        # plan/oracle gates
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit build/aigen_bench
make FILCC=/opt/fil/bin/filcc test-filc                          # Fil-C over the core
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-asan   # ASan + UBSan
make ZIG=zig release                                             # Zig release build
```

`JITKIT_DIR` must point at a jitkit checkout whose lane is already built
(`make -C ../jitkit LLVM_ROOT=... build/libjitkit.a`).

## What is gated

| Gate            | Command                     | What it proves                                                                                                                                                          |
| --------------- | --------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| plan and oracle | `make test`                 | group indexing follows declared domains; unknown key values are not groups; capacity, duplicate values, thresholds outside i32 and unknown expression nodes are refused |
| Fil-C core      | `make test-filc`            | dataset validator, plan, oracle and their test pass under Fil-C 0.686                                                                                                   |
| memory safety   | `make test-asan`            | ASan + UBSan over the generator and the harness                                                                                                                         |
| exactness       | harness                     | the kernel's counts and sums must equal the oracle's before any timing is printed; a mismatch exits non-zero                                                            |
| cross-engine    | `scripts/compare_duckdb.py` | every group's count and every aggregate matches DuckDB, slot by slot                                                                                                    |

The first bug this caught is worth keeping in the record: the generated filter
used an element-index GEP on a typed column, so an `i32` date column was read at
byte offset `i` instead of `4*i`. It passed for every third row and produced a
plausible-looking table. See `feedback/0001-milestone-one.md`.

## The plan contract

`include/aigen.h` is the whole surface: a plan is data, and an unsupported plan
is refused during validation rather than during code generation.

| Field                         | Meaning                                                                         |
| ----------------------------- | ------------------------------------------------------------------------------- |
| `filter_column`, `filter_max` | keep rows with `column <= filter_max` (i32 or i8 column)                        |
| `group_keys[]`                | i8 column plus its declared byte domain; index = `code0 + domain0*code1 + ...`  |
| `aggregates[]`                | `sum`/`count`/`avg` over an expression tree (column, const, add, sub, mul, div) |
| `group_capacity`              | declared size of the group domain; must cover the product of the domains        |

The generated kernel writes into `aigen_kernel_io` (`include/aigen_kernel.h`),
whose field offsets the generator reads with `offsetof`. There is no second copy
of the layout in the IR.

## Dataset

A columnar file: a 48-byte header, 56-byte descriptors, 64-byte aligned payloads.
The kernel `mmap`s it and reads the arrays in place, so a measurement is not
secretly a parser. See [docs/dataset-format.md](docs/dataset-format.md).

## Feedback notes

`feedback/` holds one note per decision or measurement, with the evidence that
produced it. The durable record of *why* lives there; the commit message records
*what*.
