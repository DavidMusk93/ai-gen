---
id: "0108"
title: "Parquet typed-source encode interface: zero-staging dictionary/plain paths, typed JIT plain kernels and rejected micro-variants"
status: done
priority: P1
area: [parquet, write, jit, encode, bitpack, dictionary, io, methodology, q6]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Remove u32 key staging from the winning writer path with typed direct-source dictionary/plain builders and typed JIT plain conversions, while keeping the encoder interface extensible and recording vector-IR and plan short-copy negatives"
compat: "Extends the Parquet write encoder interface with typed u8/u16/u32 source callbacks and direct-source dictionary builders; scalar C fallback remains and read/write exactness, IO byte budget, 4-of-22 bounded scope and general_sota=false are unchanged. Receipts refreshed at the new source digest."
---

# Parquet typed-source encode interface: zero-staging dictionary/plain paths, typed JIT plain kernels and rejected micro-variants

## Summary

Motivation: 0107 added a native JIT write encode lane and cut turbo write to
142.951 ms (SF1).

Profiling still showed key staging and dictionary/plain source conversion
overhead: the top-level writer converted u16/u8 columns into u32 staging
rows before dictionary building or plain encoding, and the JIT plain

interface accepted only u32 sources.

This round makes the encoder interface typed-source end to end, removes
staging copies for dictionary columns, adds typed plain JIT kernels
(u16->i32, u8->double at both scales) and records vector-IR and read-plan

micro-variants as falsifiable evidence.

### Typed source encoding path

- `aigen_parquet_write.h` extends the pure-C encoder interface with
  `plain_u8_d1`, `plain_u8_d100` and `plain_u16_i32` beside `plain_d1` and
  `plain_d100`; all remain optional with per-column scalar fallback.
- Writer `write_chunk` now takes the typed column pointer and element width
  directly from the compact columns. Dictionary construction uses specialized
  `dictionary_build_u16` (65536 direct map), `dictionary_build_u8` (stack
  256-entry map) and the existing `dictionary_build` for u32 price; plain
  encoding dispatches to typed JIT kernels or exact scalar loops. The top-level
  `keys` staging buffer and its 18M element fill loop are removed.
- `aigen_parquet_write_codegen`/lane generate `parquet_plain_u8_d1`,
  `parquet_plain_u8_d100` and `parquet_plain_u16_i32` with pointer-induction
  loops; the existing width-specialized bitpack functions are unchanged.
- Kernel test covers mixed dictionary/plain and all-plain files across widths
  12/6/4, tails and every typed plain kernel, asserting bit-identical files
  and JIT chunk counts.

### Results

Paired quiet-eligible receipts at digest
`e7244085f718e6a7de7809aef35b8ffe54456038fb1c1e60ee56a0bab11c66f9`
(`docs/receipts/parquet-typed-encode-2026-12-20/`):

| Metric                             | SF1                                | SF2                                  |
| ---------------------------------- | ---------------------------------: | -----------------------------------: |
| Read fused compiled plan vs DuckDB | 33.737 vs 123.349 ms (0.273509)    | 67.292 vs 226.612 ms (0.296948)      |
| Write turbo JIT vs DuckDB COPY     | 122.668 vs 443.940 ms (0.276317)   | 251.075 vs 891.889 ms (0.281509)     |
| Write bytes JIT / DuckDB           | 53,301,130 / 51,860,307 (1.027783) | 106,565,198 / 103,683,163 (1.027797) |
| Grid turbo JIT vs scalar           | 122.94 vs 138.87 ms                | 258.66 vs 287.06 ms                  |
| Grid adaptive raw / snappy         | 75.48 / 186.68 ms                  | 158.71 / 383.52 ms                   |

Both write comparisons are exact against DuckDB readback and quiet-eligible;
the grid carried `adaptive_mixed_turbo` while the 5% byte budget rejected
plain, raw and max.

Turbo JIT cuts write time 14.2%/14.5% versus 0107 at identical bytes and is
11.5%/9.9% faster than its scalar grid arm.

The refreshed ten-scenario suite at the same digest has zero unresolved
items, geomean ratio 0.108948 (9.18x), ten wins and worst case 0.233098
(`docs/receipts/tpch-suite-typed-jit-2026-12-20/`).

Suite variation versus 0107 (0.108256) is host-run noise; the write and read
vertical slices carry the measured gain.

### Rejected exploration points

- Vector IR `<8 x i32> -> <8 x double>` plain conversion did not improve the
  JIT plain microbench (6.5 ms vs 6.2 ms for 6M values, likely scalarized by
  the target) and was reverted; scalar pointer-induction IR remains.
- Short-op 8-byte plan copy branch (`len <= 8`) did not improve SF1 read
  (34.3-36.9 ms vs 33.5-34.2 ms) and was reverted; 16-byte copy stays.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: compact typed columns                                    |
| u16 ship, u8 qty/disc, u32 price; no u32 staging                |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: encoder interface and native JIT lane                    |
| typed dictionary/plain builders; scalar oracle fallback         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: paired evidence and byte budget                          |
| bit-identical files; scalar vs JIT grid; 5% byte budget         |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Encoder callbacks are typed by source element width and output conversion;
  adding a new compact type or conversion is additive, and scalar fallback is
  selected when a callback is absent.
- Dictionary builders are templated by direct-domain source width; future
  encodings (RLE hybrid, delta) can add callbacks without touching Parquet
  framing or the auto-plan budget contract.

## Code and receipt targets

| Target                                                                | Change                                                                  |
| --------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| `include/aigen_parquet_write.h`                                       | Typed plain encoder callbacks                                           |
| `src/aigen_parquet_write.c`                                           | Direct typed dictionary builders, typed plain dispatch, staging removal |
| `src/aigen_parquet_write_codegen.c`, `src/aigen_parquet_write_lane.c` | Typed plain JIT kernels and lookups                                     |
| `tests/test_parquet_write_kernel.c`                                   | Bit-identical coverage for typed plain and pack kernels                 |
| `docs/receipts/parquet-typed-encode-2026-12-20/`                      | Refreshed read/write receipts and eight-candidate grid                  |
| `docs/receipts/tpch-suite-typed-jit-2026-12-20/`                      | Refreshed ten-scenario suite                                            |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Paired receipts and refreshed suite at the new digest.

## Decision log

| Observation                                                                | Decision                                                                      |
| -------------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| Writer staged u16/u8 columns into u32 rows for dictionary/plain encoding   | Pass typed compact pointers and element width directly; remove staging buffer |
| Generic dictionary range builder checked domain per row                    | Use typed u16/u8 builders with direct maps; keep u32 hash builder for price   |
| JIT plain interface accepted only u32 sources                              | Generate typed u8/u16 plain kernels and retain scalar fallback                |
| Explicit 8-lane vector IR did not speed plain microbench (6.5 vs 6.2 ms)   | Revert to scalar pointer-induction plain IR; record negative                  |
| 8-byte short-op branch did not speed plan read (34.3-36.9 vs 33.5-34.2 ms) | Revert; keep single 16-byte copy                                              |

## Remaining Unknowns

- Snappy probing still dominates turbo write; cache/layout or multi-page ILP
  remains the next write frontier after typed encoding.
- Read plan execution still dominates fused read and materializes all price
  bytes; selective materialization needs a cheaper dependency index.
- TPC-H completeness remains 4 of 22 and unmodified query parsing is out of
  scope; `general_sota` stays false.
