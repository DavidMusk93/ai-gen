# ai-gen

Plan-driven code generation for data-flow kernels, in C.

The [composable flow IR](docs/flow-pipeline.md) expresses full Q1 and Q6 with
the same bounded unsigned DAG, fixed-domain grouping, exact integer sums and
strict post-aggregation means. Its native direct/masked/packed/vector grid and
complete Q1/Q6 DuckDB comparator keep measurement and planner decisions
separate.

The [complete Q6 encoded pipeline](docs/q6-pipeline.md) generates decode,
filter and exact decimal aggregation in LLVM IR. See
[feedback0054](feedback/0054-q6-encoded-pipeline.md) for physical-host fusion,
native target, DuckDB2.0.1 and measured package-energy comparisons.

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

Configuration matters as much as the code. DuckDB's default is one thread per
core; the generated kernel is single-threaded, so both alignments are reported:

| Scale           | Configuration                  | ai-gen kernel | DuckDB 1.1.3 | result                        |
| --------------- | ------------------------------ | ------------: | -----------: | ----------------------------- |
| SF1 (6,001,215) | `threads=1` (aligned per core) | 61.1 ms       | 596.1 ms     | 9.75x faster, zero mismatches |
| SF1             | `threads=4` (DuckDB default)   | 51.8 ms       | 176.3 ms     | 3.40x faster, zero mismatches |
| SF0.1 (600,572) | `threads=1`                    | 5.1-6.5 ms    | 34.6-38.8 ms | 6.8-7.6x faster               |

The kernel's per-row cost is flat (10.3 ns at SF0.1, 10.5 ns at SF1) while DuckDB's
falls with scale as its fixed work amortises, and DuckDB scales further by using
more cores. Read the boundary before quoting a ratio: DuckDB's engine is general
(hash aggregate over VARCHAR keys) and parallel; the generated kernel knows the
group domain (3 x 2) and runs on one core. Both the single-table and join comparisons alternate the arms inside one loop
(feedback/0019); every receipt carries the host and engine configuration.


## Join milestone (current state)

The second query is TPC-H Q3: `lineitem` probes a hash table built from `orders`,
grouped by `(l_orderkey, o_orderdate, o_shippriority)` with `SUM(price*(1-discount))`
and `COUNT(*)`. The kernel is generated from the same plan data as Q1, and every
design decision below was made by a receipt, not by preference.

```text
        orders (build, sorted by o_orderkey)
             |
             v  phase 1: slot-range owners insert their own range
   +------------------------------------------------+
   | table: capacity slots, split into N contiguous |
   | ranges, one owner each (S6); chains stay       |
   | inside their range, so no two builders touch   |
   | the same slot                                  |
   +------------------------------------------------+
             |  barrier
             v  phase 2: read-only probe over disjoint row windows (S4)
        lineitem (probe)  ->  groups, counts, sums (packed stride, S3/L1)
```

| Change                                          | Effect (SF1, cc, paired)                                      | Note                                              |
| ----------------------------------------------- | ------------------------------------------------------------- | ------------------------------------------------- |
| slot-range partitioning with a phase barrier    | 52.08 ms vs 100.79 ms key partitioning (1.94x)                | [0030](feedback/0030-shared-table-slots.md)       |
| packed aggregate stride                         | 117.62 vs 133.38 ms at SF2, nothing at SF1                    | [0033](feedback/0033-compact-sums.md)             |
| clearing the table while counting               | 49.67 vs 53.81 ms                                             | [0039](feedback/0039-fused-clear-and-capacity.md) |
| **order-preserving slot** (`slot = key & mask`) | **build 4-6x faster** (144.97 -> 22.50 ms), probe also faster | [0045](feedback/0045-order-preserving-slot.md)    |
| batched probe header ignoring `run_probe`       | fixed: every two-phase arm had counted each row twice         | [0047](feedback/0047-batched-phase-gate-bug.md)   |

The order-preserving slot works because both files are clustered by the join key:
the hash was destroying locality the data already had. It requires the table to hold
every key, which the policy checks.

Against DuckDB, both arms at the same thread count, alternating inside one loop:

| Scale                   | Arm                          | ours      | DuckDB    | ratio | rounds won |
| ----------------------- | ---------------------------- | --------: | --------: | ----: | ---------: |
| SF1 (1.5M / 6.0M rows)  | 4 slot owners vs `threads=4` | 61.26 ms  | 162.50 ms | 0.377 | 11/11      |
| SF1                     | 2 owners vs `threads=2`      | 93.03 ms  | 246.37 ms | 0.383 | 11/11      |
| SF2 (3.0M / 12.0M rows) | 4 owners vs `threads=4`      | 168.90 ms | 280.20 ms | 0.487 | 11/11      |

Ratio = ours / DuckDB. The relMAD of the ratio was 0.10-0.26, so the claim is
"faster in every paired round" plus the median; receipts in
[docs/receipts/](docs/receipts/).

### The plan is a function of the data

`src/aigen_join_policy.c` maps measured inputs (groups, cores, free memory,
aggregate and carried counts, whether the inputs are clustered by the join key) to a
candidate, and `scripts/check_policy.py` fails when the policy disagrees with a
receipt. Thresholds cite the feedback note that measured them.

### What the join line closed

Each of these was measured and rejected, with the number that rejected it:
probe prefetch, batched probe (unresolved, not rejected), runtime filter, build
prefetch (+83%), permutation-array radix build, bucketed build input (the scatter
costs what the build saves), epoch table reset, sorted-predicate row skip (needs the
wrong clustering), probe prefilter (49% pass rate makes compaction a byte loss).
See `feedback/` 0015-0047.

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
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-lane    # join kernel + policy gates
make verify                                                      # formal model of the join kernel
make check-policy                                                # policy vs the scale receipts
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-asan   # ASan + UBSan
make ZIG=zig release                                             # Zig release build
```

`JITKIT_DIR` must point at a jitkit checkout whose lane is already built
(`make -C ../jitkit LLVM_ROOT=... build/libjitkit.a`).

## What is gated

| Gate               | Command                     | What it proves                                                                                                                                                          |
| ------------------ | --------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| plan and oracle    | `make test`                 | group indexing follows declared domains; unknown key values are not groups; capacity, duplicate values, thresholds outside i32 and unknown expression nodes are refused |
| Fil-C core         | `make test-filc`            | dataset validator, plan, oracle and their test pass under Fil-C 0.686                                                                                                   |
| memory safety      | `make test-asan`            | ASan + UBSan over the generator and the harness                                                                                                                         |
| exactness          | harness                     | the kernel's counts and sums must equal the oracle's before any timing is printed; a mismatch exits non-zero                                                            |
| cross-engine       | `scripts/compare_duckdb.py` | every group's count and every aggregate matches DuckDB, slot by slot                                                                                                    |
| formal model       | `make verify`               | nine kernel invariants (S1, S2, S2b, S3, S4, S5, S6, S7, L1) enumerated exhaustively, with mutations that must be caught                                                |
| join kernel        | `make test-lane`            | partitions 1/2/4, batches 1-8, private and slot-partitioned tables, both slot functions, the fused clear contract, and the adaptive policy cases                        |
| policy vs receipts | `make check-policy`         | the policy's candidate must be the fastest eligible arm of the scale receipt that decided it                                                                            |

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
