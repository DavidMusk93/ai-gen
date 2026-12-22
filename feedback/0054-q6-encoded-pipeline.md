---
id: "0054"
title: "Q6 encoded fusion, native target and paired package energy"
status: done
priority: P1
area: [plan, codegen, perf, tools]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Measured specialization of a complete fixed-schema Q6 pipeline"
compat: "Existing Q1/Q3 and legacy Q6 remain independent"
---

# Q6 encoded fusion, native target and paired package energy

## Summary

The new path specializes storage widths, all Q6 predicates and exact decimal
reduction in LLVM IR. It removes a materialized decode stage, then
separately selects the physical host CPU.

auto-plan carries `fused_native` at both scales. The latest paired
comparison with DuckDB2.0.1 passes exact SUM and audit COUNT.

| Measurement, median ms      | SF1    | SF2    |
| --------------------------- | ------ | ------ |
| staged generic, fusion pair | 22.667 | 45.170 |
| fused generic, fusion pair  | 11.617 | 23.064 |
| fused generic, native pair  | 11.493 | 23.112 |
| fused native, native pair   | 2.933  | 6.514  |
| ai-gen, DuckDB pair         | 3.215  | 6.642  |
| DuckDB2.0.1, DuckDB pair    | 23.678 | 45.921 |

Fusion reduces execution time48.75%/48.94%. Native target separately reduces
time74.48%/71.81%. The paired ai-gen/DuckDB ratio is0.1358/0.1446. All final
rounds pass the predeclared1% floor, relMAD<=0.10 and quiet-host gates.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| selected CPU package    | 0.489928   | 3.234611   | 0.951596   | 6.217941   |
| its DRAM domain         | 0.059808   | 0.395337   | 0.125811   | 0.761589   |

Package energy is84.85%/84.70% lower in these observation windows. RAPL
includes background and idle energy on package0, plus ai-gen IPC. The
domains are reported separately without subtraction or addition.

It is not task-exclusive energy or a claim about all database workloads.

## Architecture / Flow

```text
graph: flat
[real Parquet] -> [exact fixed-width exporter] -> [8-byte encoded row]
[encoded row] -> [IR decode] -> [24-byte scratch row] -> [IR aggregate]
[encoded row] -> [fused IR loads, predicates, product and aggregate]
[exact SUM/COUNT] -> [21 alternating pairs] -> [auto-plan, margin1%]
[fused generic] -> [separate native-target pair] -> [selected fused native]
[selected lane] -> [11 DuckDB pairs, threads1] -> [time + perf + RAPL receipts]
```

The host owns load, admission, scratch and batch orchestration. Generated IR
owns every decode/filter/product/reduction operation. jitkit owns
compilation, target snapshots, object identity and executable mappings.

One lane is live per measurement visit; preparation, oracle, warmup and
teardown are excluded.

Data retains real Parquet order. SF1 has6,001,215 rows and SF2
has11,997,996.

The exporter proves decoded dates, quantities, prices and discounts equal
the original values, rejects NULL and lossy values, and archives both
SHA256s.

The new complete query includes quantity<24; the historical Q6 plan did not.

## Code targets

| Boundary                   | Files                                                                 |
| -------------------------- | --------------------------------------------------------------------- |
| storage/admission/oracle   | `include/aigen_q6.h`, `src/aigen_q6.c`                                |
| generated IR               | `src/aigen_q6_codegen.c`                                              |
| lane ownership             | `src/aigen_q6_lane.c`                                                 |
| measurement                | `src/aigen_q6_bench.c`, `scripts/bench_q6.py`                         |
| exact export/comparison    | `scripts/export_q6.py`, `scripts/compare_q6.py`                       |
| host/perf/energy authority | `scripts/q6_protocol.py`, `scripts/auto_plan.py`                      |
| regressions                | `tests/test_q6.c`, `tests/test_q6_kernel.c`, `tests/test_q6_tools.py` |

## Verification gates

Pure-C tests, native LLVM lane suite, Fil-C, ASAN/UBSAN and the existing
join policy gates pass.

The finite implementation model completes288 states with zero pending
states; DropTail violates FusedComplete, then the correct model passes
again.

Real JIT replay truncates4097 to4096 and loses one selected row and its
exact revenue. Byte-load bounds, zero input and both batch boundaries also
have real tests.

Source/model/config hashes accompany the formal record.

The physical measurement uses Xeon Platinum8336C, affinity16, threads1,
LLVM14 and a Zig Clang release harness.

The remote checkout's Git metadata still names its original baseline; source
hashes, lane hash and release binary hash identify the copied source
actually measured.

Public receipts anonymize workspace prefixes while preserving hashes. No
generated TPC-H data is in Git.

## Decision log

1. The design-only finite model passed before C implementation; its relevant
   tail mutation failed. The final model maps the actual emitted loops and
   synchronous batch scheduling, with a separate production-width replay.
2. SF1 fusion-r1 is unresolved: the SMT sibling was only76.2% idle afterward.
   Its raw timing remains archived. SF1 fusion-r2 and SF2 fusion-r1 were quiet
   and favored fusion; generic/native-r1 then favored native at both scales.
3. Review caught that perf RESET does not reset enabled/running time. Earlier
   counters have cumulative timing fields and must not be interpreted as
   region durations. Subtracting the pre-enable baseline fixed this. Final
   fusion SF1-r3/SF2-r2 and native-r2 receipts remeasure the same shapes.
4. Final native cycles/row fall from5.73/5.76 to1.46/1.62, and instructions/row
   from23.03 to4.23 at both scales. These are user-region counters including
   host batching, not a proof of perfect cache or pipeline utilization.
5. DuckDB-r2 uses the corrected perf binary and readable RAPL domains. Both
   exactness, timing stability and energy stability pass. The SF1 ai-gen
   package relMAD is0.093, close to the0.10 gate; keep the raw samples.
6. Native compilation ledger CPU is12.02/12.25ms, objects1664 bytes versus
   generic672. At reuseN the ledger contribution is about12ms/N. A ledger-only
   model reaches one-query break-even against the DuckDB time saved here;
   engine startup, data preparation and CPU/wall-time differences prevent
   calling that a complete end-to-end break-even measurement.

Authoritative files are under `docs/receipts/q6-2026-12-17/`: final fusion
SF1-r3/SF2-r2, native-r2, DuckDB-r2, their auto-plans, real data export
records and the final good/mutation/rerun formal evidence.

Earlier and unresolved receipts remain available with their original
protocol.

This establishes a concrete storage/decode/aggregate specialization
capability. DuckDB uses an exact DECIMAL in-memory table; ai-gen uses
compact encoded SoA.

SQL dispatch/fetch is timed for DuckDB and encoded decoding/batching is
timed for ai-gen. Parsing and loading are excluded for both.

Further work should generalize plan composition and measure more queries and
representations; this result does not establish a universal database
advantage.
