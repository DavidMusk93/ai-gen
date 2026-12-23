---
id: "0140"
title: "Native full-chain M0/M1: root raw source/sink and plan-driven relational JIT for Q2"
status: done
priority: P1
area: [fullchain, raw-source, sink, relational, jit, q2, fair-duel, architecture]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Beat DuckDB end to end on identical raw TPC-H Q2 TSV files with a generic plan-driven LLVM kernel path, exact answers and source+query+sink timed"
compat: "Adds root-native aigen_raw/aigen_tsv_sink and generic aigen_rel plan/codegen/lane/bench plus Q2 declarative plan; keeps fair/ untouched as the historical hand-written baseline. New root source files change repo_digest and require refreshed suite/Parquet receipts."
---

# Native full-chain M0/M1: root raw source/sink and plan-driven relational JIT for Q2

## Summary

The input-aligned fair arm proved the raw-input protocol but its hand-written
C loops were rejected as not native `ai-gen`. M0/M1 replace that path with
root-native primitives and a generic relational engine:

- whole-file mapped TSV source with column projection, exact typed dates and
  `DEC2`, offset/length string slices and no per-row allocation;
- buffered streaming TSV sink with manual exact formatting;
- a declarative relational plan of generic operators (scan, filter,
  inner/semi/anti hash join with composite keys, grouped
  SUM/COUNT/MIN/MAX, stable top-N, sink);
- LLVM-C IR generated per plan node and executed through the jitkit lane;
- a generic C reference runner over the same plan and raw inputs.

On Q2 at SF1/SF2, the timed window includes plan finalization, JIT
preparation, raw parse, pipeline execution and sink write.

`ai-gen` lands at 0.544908x and 0.467947x of DuckDB (1.835x and 2.137x
faster), exact against both the generic C reference and DuckDB, with both
receipts eligible and quiet-verified.

### Exploration 1 (accepted): root raw source/sink contract

- `include/aigen_raw.h`, `src/aigen_raw.c`: maps regular files read-only
  (`mmap`, `POSIX_MADV_SEQUENTIAL`), parses projected fields in one pass
  with SWAR newline counting for exact allocation, stores strings as
  `{offset,length}` slices relative to the mapping, keeps exact signed
  `i32`/`i64`/`dec2`/`date` conversions and rejects wrong field counts or
  malformed values with file/line/column diagnostics.
- `include/aigen_tsv_sink.h`, `src/aigen_tsv_sink.c`: 1 MiB buffered writer
  with manual integer, `DEC2`, date and string formatting; no per-value
  stdio call.
- `tests/test_raw.c`: projection/reordering, CRLF, final line without
  newline, slice content, decimal padding and extremes, malformed inputs and
  canonical sink bytes; included in `make test` and `make test-filc`.

### Exploration 2 (accepted): generic relational plan and JIT kernels

- `include/aigen_rel.h`, `src/aigen_rel.c`: plan/expression model, finalize
  and schema/type admission, generic reference runner, stable top-N, digest
  and sink writer.
- `src/aigen_rel_codegen.c`: emits one LLVM function per filter, join
  build/probe and group node over `aigen_rel_io`; no query-name branch.
  Filter expressions lower arithmetic/comparisons/boolean logic, string
  equality/prefix/suffix (literal compares unrolled with bounds guards);
  joins hash composite fixed-integer keys into a head table with chains and
  emit INNER/SEMI/ANTI; group kernels linear-probe a group table, compare
  stored representative rows and update exact accumulators.
- `src/aigen_rel_lane.c`, `include/aigen_rel_lane.h`: jitkit module
  preparation, kernel lookup, row/slot bounds, output capacity derived from
  max build-chain length, and teardown ledger check.
- `src/aigen_rel_tpch.c`: Q2 declared as the generic operator graph:
  `region EUROPE -> nation -> supplier`, `part size=15 AND ENDS BRASS ->
  partsupp -> supplier`, `MIN(ps_supplycost) BY p_partkey`, composite
  `(p_partkey, ps_supplycost)` join, top-100, sink.
- `tests/test_rel.c` (reference-only gate) and `tests/test_rel_kernel.c`
  (generic and native lane versus reference on Q2 and operator fixtures).

### Exploration 3 (accepted): JIT optimization level measured

Q2 SF1 came with a 29-76 ms preparation cost depending on the LLVM pipeline.
The IR is memory-bound, so higher optimization levels added prep time
without reducing execution time.

| JIT opt level | Total    | Compile | Execute | Decision |
| ------------- | -------: | ------: | ------: | -------- |
| `0`           | 90.1 ms  | 29.1 ms | 61.1 ms | accepted |
| `1`           | 129.0 ms | 69.2 ms | 59.8 ms | rejected |
| `2`           | 136.3 ms | 76.4 ms | 59.9 ms | rejected |
| `3`           | 136.0 ms | 76.5 ms | 59.5 ms | rejected |

### Exploration 4 (accepted): Q2 full-chain receipts

- `scripts/compare_rel_tpch.py` runs 11 alternating paired rounds on one
  quiet core, verifies every output against a DuckDB in-memory oracle,
  and binds the raw manifest, repo digest, binary SHA, host and answer SHA.
- `q2` SF1 and SF2 receipts are both `eligible: true`; `ai-gen` includes
  JIT preparation and raw source parsing in the timer.

## Architecture / Flow

```text
+-------------------------------------+
| layer: root raw source/sink         |
| mapped TSV, typed slices, chunks    |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: declarative relational plan  |
| scan/filter/join/group/topn/sink    |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: LLVM-C kernels via jitkit    |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: paired full-chain receipt    |
| raw parse + query + sink timed      |
+-------------------------------------+
```

## Code and receipt targets

| Target                                                            | Change                                               |
| ----------------------------------------------------------------- | ---------------------------------------------------- |
| `include/aigen_raw.h`, `src/aigen_raw.c`                          | Root-native zero-allocation typed TSV source         |
| `include/aigen_tsv_sink.h`, `src/aigen_tsv_sink.c`                | Root-native buffered exact TSV sink                  |
| `include/aigen_rel*.h`, `src/aigen_rel*.c`                        | Generic relational plan, reference, codegen and lane |
| `src/aigen_rel_bench.c`                                           | Oracle-first full-chain bench CLI                    |
| `scripts/compare_rel_tpch.py`                                     | Paired raw-input full-chain comparator               |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c` | Toolchain-free and LLVM lane gates                   |
| `docs/receipts/native-fullchain-2026-12-23/`                      | Q2 SF1/SF2 receipts and raw manifests                |
| `docs/receipts/tpch-suite-native-2026-12-23/`                     | Refreshed 46-scenario suite receipts and plan        |
| `docs/receipts/parquet-native-2026-12-23/`                        | Refreshed Parquet read/write receipts and grids      |
| `docs/native-fullchain.md`                                        | Protocol, architecture and results                   |

## Verification gates

- `make test`: raw source/sink and relational reference tests pass.
- `make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-lane`:
  `build/test_rel_kernel` passes generic and native Q2 and operator fixtures.
- Paired Q2 SF1/SF2 receipts: 11 alternating rounds each, exact answers,
  quiet checks and relMAD <= 0.10 at the recorded source digest.
- All 46 TPC-H suite receipts and Parquet read/write receipts were refreshed
  at the new source digest `4dcea52ea7ffd1f5dc405576183409dd3845b626d4abe9f2d62738c28d47f85a`.
- Refreshed suite summary: 46 scenarios, 22 distinct queries, 2 scales,
  0 unresolved, 46 wins, worst 0.401070, geometric mean 0.029732 (33.63x),
  `next_action=terminal`, claim `general-tpch-sota`.
- Refreshed Parquet ratios: read 0.232833/0.255317, write
  0.278308/0.291666 with `adaptive_mixed_turbo` carried.
- Documentation/privacy gates: `make lint-docs`, `check-public-tree.py`,
  `git diff --check`.

## Results

| Query | Scale | ai-gen     | DuckDB     | Ratio    | Speedup | relMAD (ai / duck) | Exact |
| ----- | ----- | ---------: | ---------: | -------: | ------: | ------------------ | ----- |
| Q2    | SF1   | 91.457 ms  | 167.839 ms | 0.544908 | 1.835x  | 0.00281 / 0.02178  | true  |
| Q2    | SF2   | 158.442 ms | 338.589 ms | 0.467947 | 2.137x  | 0.00355 / 0.01866  | true  |

The SF1/SF2 timed totals split into 28.838/28.994 ms JIT preparation,
62.489/128.721 ms source parse plus relational pipeline, and
0.142/0.158 ms sink write.

M2 later regenerated the shared native Q2 receipts and refreshed suite/Parquet
receipts at digest `34e3c7a4f649bfc457715415cd4d89702262fa264cab323300a6b1249c157b5b`.

Current values live in `feedback/0141-native-fullchain-m2-q20-q21.md` and
`docs/native-fullchain.md`.

## Decision log

| Observation                                                       | Decision                                                        |
| ----------------------------------------------------------------- | --------------------------------------------------------------- |
| Hand-written C loops in `fair/` are not native `ai-gen`           | Keep `fair/` as historical baseline only                        |
| Whole-file mapping plus typed slices removes per-row allocations  | Root raw source reads only projected fields and stores slices   |
| Higher JIT opt levels add 40-47 ms without changing execution     | Use `opt_level=0` and charge JIT preparation in the timed path  |
| Generic operator plan expresses Q2 with no query-specific C loops | Emit IR per operator node from the same plan and expression API |
| Q2 full-chain beats DuckDB at both scales with JIT prep included  | Record paired receipts and make this the primary fair duel      |

## Remaining Unknowns

- Only Q2 is covered by the native full-chain receipts; Q20/Q21 require
  grouped-post-aggregate predicates or semi/anti joins with composite keys
  and are the next M2 target.
- The remaining TPC-H shapes and Parquet source/sink reuse remain M3 work.
- The 29 ms fixed JIT preparation cost dominates small queries; batching or
  sharing compiled operator kernels across plans is an open optimization.
- `fair/` receipts keep their historical repository digest and represent the
  hand-written baseline, not the native engine path.
