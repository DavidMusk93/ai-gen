---
id: "0105"
title: "Parquet JIT decode and compressed IO: validated fast Snappy, width-specialized decoders and write compressor optimization"
status: done
priority: P1
area: [parquet, jit, decode, codegen, snappy, io, write, q6]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Move Parquet hot work closer to JIT and machine limits: validate pages at admission, run a trusted fast Snappy decoder, generate width-specialized LLVM bit-packed/RLE index decoders with narrow outputs, and optimize the write compressor with fragment hash tables, fast match extension and bounded-domain dictionaries"
compat: "Extends the Parquet read/write modules with admission-validated fast decode, JIT RLE/bit-packed decoders and narrow scan batches, plus writer dictionary/compressor optimizations; existing flow/join/Q6 contracts are unchanged. Receipts are refreshed at the new source digest; completeness remains 4 of 22 and general_sota stays false."
---

# Parquet JIT decode and compressed IO: validated fast Snappy, width-specialized decoders and write compressor optimization

## Summary

Motivation: the 0103/0104 Parquet vertical slices proved exact end-to-end
paths, but read profiling showed Snappy decompression (55%) and scalar RLE
index decode (25%) dominated, with the JIT filter kernel around 6%;

write profiling showed the scalar Snappy compressor and repeated dictionary
scans dominated. This round attacks those measured bottlenecks while keeping
the same evidence and exactness contract.

### Read path: admission-validated fast decode plus JIT RLE decoders

- Prepare now validates every dictionary data page with the checked Snappy and
  RLE decoders, proves exact output/input coverage and records per-column bit
  widths and dictionary maxima.
- The fused read path uses a trusted fast Snappy decoder only on admitted
  immutable pages: per-tag bounds branches are removed and short literals/copies
  use padded 16-byte overcopy; malformed inputs still fail closed in prepare.
- The LLVM module now generates width-specialized RLE/bit-packed index decoders
  for the widths observed in the file (real lineitem uses 12/6/4 bits) plus a
  narrow scan kernel whose index loads are u16/u8/u32 according to dictionary
  cardinality. Index materialization shrinks from 72 MB to 24 MB and bit
  unpacking moves into generated IR with 8-value group extraction and tail
  handling.

### Write path: fragment Snappy compressor and bounded dictionaries

- Snappy compression now processes 64 KiB fragments with a compact `uint16_t`
  hash table, 64-bit match extension, single-tag extended literals and the
  reference-style skip heuristic.
- Dictionary construction uses direct-index maps for bounded ship/qty/discount
  domains and avoids copying the price column into a staging key buffer.

### Results

Paired receipts at source digest `a2b6918872f5f15f87218c10ed19d83a48042feba63f28a632f1d2018d8a0dd4`
(quiet-eligible, exact against DuckDB):

| Scenario | Read fused 0103 -> 0105         | Read ratio vs DuckDB | Write adaptive 0104 -> 0105     | Write time ratio vs DuckDB | Bytes SF1/SF2 vs DuckDB |
| -------- | ------------------------------- | -------------------- | ------------------------------- | -------------------------- | ----------------------- |
| SF1      | 96.571 ms -> 74.253 ms (-23%)   | 0.802706 -> 0.629073 | 401.900 ms -> 277.198 ms (-31%) | 0.905496 -> 0.614266       | 0.993916                |
| SF2      | 193.013 ms -> 149.308 ms (-23%) | 0.854130 -> 0.661063 | 819.905 ms -> 561.761 ms (-31%) | 0.900399 -> 0.625284       | 0.993897                |

Read-only region perf on the timed SF1 path measured 358,498,490
instructions and 216,260,605 cycles after JIT decode, versus 729,034,890
instructions and 276,671,515 cycles for the rejected branchless Snappy

experiment.

The write grid auto-plan selects `adaptive_snappy` under the 5% byte budget
on both scales; the refreshed suite (10 scenarios) is quiet-eligible, exact,
zero unresolved, matching tree digest, geometric-mean ratio

0.104551 (9.56x) with 10 wins and worst case 0.257911.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: admission and validation                                 |
| checked Snappy/RLE validates every data page and records widths |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: JIT read decode and narrow scan                          |
| fast Snappy -> JIT width decoders -> narrow scan                |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: write encode and compressed IO                           |
| bounded domains -> bitpack -> fragment Snappy -> IO             |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Admission validation is the trust boundary for fast decode; new codecs or
  page versions extend the checked admission first.
- Generated decode functions are selected by observed width; files with
  widths above 16 bits or plain encodings fall back to the checked C path.
- The writer's fragment compressor and direct-domain dictionary builders are
  isolated candidates that can be paired against row-group or codec variants
  under the IO byte budget.

## Code and receipt targets

| Target                                                       | Change                                                                                 |
| ------------------------------------------------------------ | -------------------------------------------------------------------------------------- |
| `src/aigen_parquet.c`                                        | Admission validation, trusted fast Snappy decoder, narrow scan and width metadata      |
| `src/aigen_parquet_codegen.c`, `src/aigen_parquet_lane.c`    | Generated width-specialized RLE/bit-packed decoders and narrow filter/aggregate kernel |
| `src/aigen_parquet_write.c`                                  | Fragment Snappy compressor, 64-bit match extension, bounded-domain dictionary maps     |
| `tests/test_parquet_kernel.c`, `tests/test_parquet_tools.py` | Wide-width/tail JIT decode gate and fast read of writer output                         |
| `docs/receipts/parquet-jit-decode-io-2026-12-19/`            | Refreshed read/write comparison and write grid receipts                                |
| `docs/receipts/tpch-suite-jit-2026-12-19/`                   | Refreshed ten-scenario suite and plan-suite                                            |

## Verification gates

- Local/remote `make verify test`, `make test-lane`, `make test-asan`,
  `make test-filc`, `make test-flow-tools`, `make test-parquet-tools`,
  `make test-suite-tools`, `make check-policy`, `make lint-docs`,
  `scripts/check-public-tree.py`, code-lint and mr-lint.
- Real SF1/SF2 read/write paired receipts and refreshed suite at source digest
  `a2b6918872f5f15f87218c10ed19d83a48042feba63f28a632f1d2018d8a0dd4`:
  `docs/receipts/parquet-jit-decode-io-2026-12-19/` and
  `docs/receipts/tpch-suite-jit-2026-12-19/`.

## Decision log

| Observation                                                                                | Decision                                                                                                                 |
| ------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------ |
| Read profile showed Snappy 55%, C RLE decode 25%, JIT filter ~6%                           | Validate pages at prepare, fast-decode admitted Snappy, generate width-specialized JIT decoders and narrow index batches |
| Price page holds nearly all Snappy tags while predicate pages are literal-heavy            | Keep full fast Snappy on price for exactness; measure JIT decode gains before considering selective materialization      |
| Write profile showed Snappy compression and dictionary scans dominated                     | Use fragment hash table uint16, 64-bit match extension, extended literals, skip heuristic and direct-domain maps         |
| Branchless Snappy tag loop measured slower (94.3 ms vs 74.2 ms, 729M vs 358M instructions) | Reject branchless variant and keep branchy fast decoder; record negative result                                          |

## Remaining Unknowns

- Snappy tag processing remains the largest read cost on the price page;
  selective decompression or SIMD tag handling is the next candidate.
- Writer bitpacking and plain conversion are still scalar C; JIT-encoded write
  transcodes remain future work.
- TPC-H completeness remains 4 of 22 and unmodified SQL parsing is out of
  scope; `general_sota` stays false.
