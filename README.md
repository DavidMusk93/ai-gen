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

## Result

TPC-H SF0.1 (600,572 lineitem rows), Q1 shape, same host, both sides excluding
file parsing from the timed region. The kernel side is the plan/strategy pair the
auto-bench loop carried forward (`q1_noavg`, `scalar`, O3); DuckDB runs the same
aggregation (the dropped AVG slots are derivable from SUM and COUNT, so the
answer is identical).

| Rows            | Engine                        | median       | per row  | result                                 |
| --------------: | ----------------------------- | -----------: | -------: | -------------------------------------- |
| 600,572 (SF0.1) | ai-gen generated kernel       | 6.49-6.56 ms | 10.8 ns  | matches oracle and DuckDB slot by slot |
| 600,572 (SF0.1) | DuckDB 1.1.3, in-memory table | 27.1-38.0 ms | 45-63 ns | baseline                               |
| 6,001,215 (SF1) | ai-gen generated kernel       | 63.06 ms     | 10.51 ns | matches DuckDB, zero mismatches        |
| 6,001,215 (SF1) | DuckDB 1.1.3, in-memory table | 180.47 ms    | 30.07 ns | baseline                               |

That is **4.2-5.8x at SF0.1 and 2.86x at SF1** on this host. The ratio narrows with
scale because the kernel's per-row cost is flat (10.3 ns and 10.4 ns) while
DuckDB's falls as its fixed work is amortised; the kernel is compute-bound, not
bandwidth-bound, and that is the next thing the loop has to attack. Read the boundary before quoting it: DuckDB's engine is
general (hash aggregate over VARCHAR keys), the generated kernel knows the group
domain is closed (3 x 2), so it groups by an index into a 48-byte accumulator
block and never builds a hash table. That is the trade a plan-driven generator is
supposed to make.

## Plans in the space

| Plan         | Shape                                               | What it tests                                                      |
| ------------ | --------------------------------------------------- | ------------------------------------------------------------------ |
| `q1`         | 2 keys, 8 aggregates, 98.6% selective               | the dense-aggregate case                                           |
| `q1x`        | 3 keys (24 groups), 8 aggregates                    | a wider group domain                                               |
| `q1_noavg`   | 2 keys, 6 aggregates                                | whether derivable AVG slots pay                                    |
| `q6`         | 4 predicates, 1 aggregate, 4.2% selective, no group | whether the strategy verdicts hold when the predicate is selective |
| `probe_scan` | same scan as `q1_noavg`, COUNT only                 | cost split (never ranked)                                          |

## Where the filter actually saves work

Pruning is only as good as the data layout:

| Layout (SF1)                 | blocks that may match | no pruning              | pruning      | effect                |
| ---------------------------- | --------------------: | ----------------------: | -----------: | --------------------: |
| unclustered (orderkey order) | 100%                  | 77.4-79.4 ms (SF2, 12M) | 77.4-82.1 ms | none / slightly worse |
| clustered by ship date       | 15.2%                 | 16.04 ms                | 9.36 ms      | **1.71x**             |

And the same query against DuckDB, which is the uncomfortable half:

| Dataset               | ai-gen   | DuckDB   | ratio           |
| --------------------- | -------: | -------: | --------------: |
| SF1 clustered         | 9.30 ms  | 40.18 ms | 4.32x faster    |
| SF2 unclustered (12M) | 80.39 ms | 70.12 ms | 0.87x -- slower |

`AIGEN_BLOCK_STATS=1` prints per-predicate and conjunction block selectivity, so
the kernel's behaviour is predicted by a number rather than explained after the
fact.

## A second input: the join pipeline

The plan space now includes a two-input shape, TPC-H Q3: orders joined with
lineitem, both sides filtered, revenue grouped by order, top 10 by revenue.

| Arm (SF0.1: 150k orders x 600k line items) | median   | exactness                                  |
| ------------------------------------------ | -------: | ------------------------------------------ |
| ai-gen reference pipeline                  | 50.68 ms | identical to DuckDB on all ten answer rows |
| DuckDB 1.1.3                               | 65.38 ms | baseline                                   |

It is a **reference pipeline, not a generated kernel** -- the kernel for joins is
the next milestone, and this stage exists so it has an ABI and a gate to be wrong
against. See [feedback/0011](feedback/0011-join-pipeline.md).

## A second operator stage inside the kernel

`local_partial` keeps a block-local accumulator and merges once per block, so the
global table is touched `rows / block_size` times instead of once per row. On SF1
it beats the scalar baseline by 12% (62.45 vs 71.27 ms) and still loses to the
vector accumulator (54.40 ms): reducing *how often* the table is touched is worth
less than touching it with one vector operation instead of four scalars.

| Strategy (SF1, `q1_noavg`) | median   | ns/row |
| -------------------------- | -------: | -----: |
| `scalar`                   | 71.27 ms | 11.88  |
| `local_partial`            | 62.45 ms | 10.41  |
| `vec4`                     | 54.40 ms | 9.07   |

The next candidate the split names is `local_partial_vec4`: both levers at once.

### The join is in the loop too

`JOIN_GRID_RECEIPT=<path> ./build/aigen_join_bench <orders> <lineitem>` measures six
join candidates with paired rounds and writes an auto-bench receipt, so
`scripts/auto_plan.py` decides the join round exactly as it decides a single-table
one. SF0.1 result: baseline 12.08 ms, runtime filter +8.6%, prefetch +9.9 to
+35.1% -- all dropped, all with their relMAD.

## The loop that chooses the kernel

The direction is not chosen by a reviewer. `aigen_autobench` measures the cross
product of plan shapes, code-generation strategies and optimization levels under
one protocol, and `scripts/auto_plan.py` turns the receipt into the next round.

| Round   | Candidates                                           | Decision                                                                           |
| ------- | ---------------------------------------------------: | ---------------------------------------------------------------------------------- |
| r1      | 18 (3 plans x 3 strategies x 2 opt levels), 9 rounds | `q1_noavg/scalar/O2` 6.96 ms, leading by 17.8%; 3 candidates ineligible for relMAD |
| plan r1 | —                                                    | keep 1, drop 14 with the percentage that dropped them, retry 3 unstable            |
| r2      | 4, 15 rounds                                         | `q1_noavg/scalar` 6.18-6.29 ms; O2 vs O3 lead 1.75% < 3% margin                    |
| plan r2 | —                                                    | carry `q1_noavg/scalar/O3`, tie broken by compile CPU and recorded as a tie        |

| Question                 | Answer from the receipt                                                                                  |
| ------------------------ | -------------------------------------------------------------------------------------------------------- |
| branchless accumulation? | no, 20-23% slower: the predicate is 98% predictable and always-accumulating eight aggregates is not free |
| 4-row unrolling?         | no, 17-18% slower                                                                                        |
| keep AVG slots?          | no, dropping the two derivable AVG aggregates is an 18.7% win                                            |
| a third group key?       | 31-38% slower (24 groups instead of 6)                                                                   |
| O2 or O3?                | indistinguishable at the 3% margin; compile CPU breaks the tie                                           |

Raw receipts and plans are committed in [docs/receipts/](docs/receipts/) as
`autobench-r*.json` and `autoplan-r*.json`; `feedback/0002` records what the loop
refused to do.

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
