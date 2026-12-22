---
id: "0055"
title: "Composable flow IR and complete Q1 physical-host evidence"
status: done
priority: P1
area: [plan, codegen, perf, tools]
created: 2026-12-17
updated: 2026-12-17
target_gain: "One bounded IR generator for fixed-schema data pipelines"
compat: "Existing Q1/Q3 and independent encoded Q6 APIs remain available"
---

# Composable flow IR and complete Q1 physical-host evidence

## Summary

`aigen_flow` composes encoded loads, predicates, unsigned expression DAGs,
fixed-domain groups, multiple exact sums/counts and strict means in one
generated row loop.

Q1, Q6 and a custom addition plan use the same generator. The generator
contains no query-specific branch; jitkit remains the LLVM C compilation and
native-code ownership layer.

The final complete Q1 comparisons use DuckDB2.0.1, one thread on the same
physical core, eleven alternating pairs and immutable real TPC-H data.

| Measurement, median ms | SF1        | SF2        |
| ---------------------- | ---------- | ---------- |
| ai-gen Q1              | 18.293179  | 36.497480  |
| DuckDB Q1              | 248.624529 | 489.862703 |
| ai-gen / DuckDB        | 0.073578   | 0.074506   |

Integer SUM/COUNT values match exactly. C and generated IR means match
exactly.

DuckDB DOUBLE averages meet the predeclared relative/absolute1e-12
comparator; maximum observed absolute deltas are6.938894e-18/7.275958e-12.

The second delta is admitted by the relative bound, not by silently widening
the absolute bound. All final timing, quiet-host and energy stability gates
pass.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| selected CPU package    | 2.608148   | 34.519259  | 5.016955   | 66.052871  |
| its DRAM domain         | 0.307820   | 3.933033   | 0.610363   | 7.716356   |

Package observations are92.44%/92.40% lower. RAPL includes package background,
idle and ai-gen IPC; package and DRAM are separate domains and are not added.
These are observation-window energy measurements, not task-exclusive energy.

## Architecture / Flow

```text
graph: flat
[real Parquet] -> [exact exporter] -> [immutable 11-byte/row SoA]
[SoA + actual ranges] -> [bounded overflow admission] -> [declarative plan]
[plan] -> [LLVM C expressions] -> [jitkit native lane]
[lane] -> [decode/filter/group/sums in one loop] -> [strict final means]
[direct or masked] -> [21 alternating pairs] -> [auto-plan, margin1%]
[selected direct] -> [11 DuckDB pairs] -> [time + region perf + RAPL]
```

The API admits24 topologically ordered CONST/COLUMN/ADD/SUB/MUL nodes, eight
sums, eight groups, two mixed-radix group columns and four means.

Unsigned subtraction must stay nonnegative; expressions and whole-input
reductions must fit u64. Schema/domain checks and actual range scans precede
lane compilation.

Input and plan remain unchanged for the lane lifetime. The host schedules
complete2048-row batches, including tails; all hot row arithmetic is IR.

Q1 includes its shipdate cutoff, returnflag/linestatus grouping, all six
exact integer reductions and three means. SF1 has6,001,215 rows; SF2
has11,997,996.

The exporter preserves source order and verifies exact reconstruction of the
original price, discount, tax, quantity, date and flag values. No generated
TPC-H data is committed.

## Code targets

| Boundary              | Files                                                                        |
| --------------------- | ---------------------------------------------------------------------------- |
| plan/admission/oracle | `include/aigen_flow.h`, `src/aigen_flow_plan.c`                              |
| encoded storage       | `src/aigen_flow_data.c`, `scripts/export_flow.py`                            |
| generic generated IR  | `src/aigen_flow_codegen.c`                                                   |
| lane ownership        | `src/aigen_flow_lane.c`                                                      |
| user-region perf      | `include/aigen_region_perf.h`                                                |
| grid and comparison   | `src/aigen_flow_bench.c`, `scripts/bench_flow.py`, `scripts/compare_flow.py` |
| protocol and decision | `scripts/flow_protocol.py`, `scripts/auto_plan.py`                           |
| real regressions      | `tests/test_flow.c`, `tests/test_flow_kernel.c`, `tests/test_flow_tools.py`  |

## Verification gates

The design-only group model was checked before C implementation. Its correct
run completes25 states with zero pending states. DropTail violates
DirectComplete; AliasStride changes radix2 to1 and violates DirectPrefix.

The correct model then passes again. A final implementation-aligned model
archives source/config hashes and repeats those checks.

Its finite scope is seven rows, two-row batches, six groups and one owner;
it excludes LLVM correctness, parsing, memory safety, general expressions
and floating means.

Real generated-code tests cover Q1, Q6, a custom DAG, both strategies, zero
input and selected tails at2049/4097.

The stride mutation modifies the actual named LLVM group-stride operand
before compilation and demonstrably misgroups the result.
Overflow/domain/file admission and strict means have separate regressions.

Pure C, native lane, Fil-C, ASAN/UBSAN, Zig release-flow, Python tooling and
existing join/policy gates pass. Changed sources pass code-lint;
documentation and the staged public tree pass their owning gates.

Measurement uses Xeon Platinum8336C, affinity16 with SMT sibling80,
threads1, LLVM14.0.6 and the Zig Clang release harness.

The copied remote checkout still has its original baseline Git metadata;
source hashes, lane hash and release binary hash identify what was actually
measured.

Public receipts anonymize workspace prefixes while retaining those
identities.

## Decision log

1. Direct/masked changes only accumulator strategy. Both use native targeting,
   identical input order, predicates, expressions and scheduling. Final
   grids run21 alternating pairs with one live lane per visit. auto-plan owns
   the predeclared1% margin and relMAD<=0.10 decision.
2. Initial masked rounds are unresolved: relMAD0.1101/0.1425 exceeds the gate.
   They and their auto-plans remain archived. Final r2 direct medians are
   18.256056/36.483762ms; masked is31.427938/62.681106ms, slower72.15%/71.81%.
   Both final candidates are eligible; auto-plan carries direct at both scales.
3. Direct compile CPU is15.56/15.71ms with1920-byte objects. Masked compilation
   is73.30/73.71ms with12736-byte objects. Masking increases both execution and
   compilation cost for this measured shape; retain the candidate and numbers.
4. Complete C startup medians are389.5/769.5ms, including load, admission,
   oracle and warmup. They are recorded separately from execution. Compilation
   and preparation are excluded from both engines' query timing. This is not
   a measured end-to-end startup advantage or complete reuse break-even claim.
5. Final user-region perf has enabled=running throughout. Median cycles are
   54,614,934/108,927,483 and instructions240,242,616/480,307,122, giving
   IPC4.3988/4.4094. Counters include host batching. These observations do not
   prove optimal CPU pipeline, cache or memory bandwidth utilization.
6. An unquiet flow receipt produces an unresolved auto-plan with no ranking.
   Every grid candidate must retain exact protocol and zero mapping growth;
   malformed or incomplete evidence is rejected before decision-making.
7. The first GitHub run failed before native lane checks: Ubuntu22.04 supplied
   Python3.10, whereas the published DuckDB2.0.1 metadata requires Python3.11
   or newer. CI now selects Python3.11 explicitly, matching the physical-host
   environment and preserving the measured engine version.
8. The second GitHub run reached the tooling gate but stopped before the
   exporter test: the explicit `import numpy` in `scripts/export_flow.py` was
   not covered by installing only DuckDB and pyarrow. CI now installs numpy as
   well. The same flow tooling tests pass with numpy2.4.6, pyarrow26.0.1 and
   DuckDB2.0.1 in the physical-host Python3.11 environment.

Authoritative raw files are under `docs/receipts/flow-q1-2026-12-17/`: final
`flow-grid-sf1-r2.json`/`flow-grid-sf2-r2.json`, their
`flow-plan-*-r2.json`, `flow-compare-sf1.json`/`flow-compare-sf2.json` and

both export receipts. Initial unstable rounds remain with original
filenames. Eight `docs/receipts/formal-flow-*-2026-12-17/` directories
preserve the design and implementation good/mutation/rerun records.

DuckDB executes complete Q1 against an in-memory exact DECIMAL table; ai-gen
executes complete Q1 against compact encoded SoA. DuckDB SQL dispatch/fetch
and ai-gen encoded loads/batching are timed.

Parsing, loading, compilation, oracle and warmup are excluded for both.

This establishes bounded plan composition and one physical-host Q1
comparison, not an advantage across general schemas, open-domain grouping,
join workloads or all database engines.
