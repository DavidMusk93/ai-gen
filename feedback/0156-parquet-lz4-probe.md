---
id: "0156"
title: "Parquet write lightweight codec probe: optional LZ4_RAW support and rejected BSS/LZ4 defaults"
status: done
priority: P3
area: [parquet, write, codec, lz4, probe]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Test Vortex-like codec composition in the Parquet writer: add a raw LZ4 codec 7 writer/reader path and probe byte-stream split, keeping the default only if speed and 5% byte budget both win."
compat: "Adds Parquet codec 7 (LZ4_RAW) support to writer and reader with roundtrip tests and an explicit adaptive_mixed_lz4 strategy; auto remains adaptive_mixed_turbo (Snappy) because LZ4 was slower."
---

# Parquet write lightweight codec probe

## Summary

Vortex's format lesson is to prefer lightweight encodings whose
decompression/write cost is bounded. Two standard Parquet experiments were
run against the Q6 write slice:

- **Byte-stream-split probe** (pyarrow on `l_extendedprice`): SNAPPY plain
  69,115,113 bytes vs BYTE_STREAM_SPLIT 84,830,926 bytes, rejected as larger.
- **LZ4_RAW codec 7**: implemented a raw LZ4 block compressor/decompressor,
  reader validation and codec-7 roundtrip tests. It reduced output size
  106,565,198 -> 94,386,169 bytes (0.886x) within the 5% byte budget versus
  DuckDB, but timed write was 254.025 ms (Snappy) vs 486.035 ms (LZ4) over 5
  alternating rounds on core 60.

Decision: keep `adaptive_mixed_turbo` (Snappy) as the auto strategy. Keep
LZ4_RAW codec 7 as an optional supported codec with tests for future
byte-budget workloads; do not route `auto` to it.

### Results

| Strategy             | median write | bytes       | bytes vs Snappy | decision         |
| -------------------- | -----------: | ----------: | --------------: | ---------------- |
| adaptive_mixed_turbo | 254.025 ms   | 106,565,198 | 1.000           | default          |
| adaptive_mixed_lz4   | 486.035 ms   | 94,386,169  | 0.886           | slower, optional |

### Design

| Component                         | Role                                           |
| --------------------------------- | ---------------------------------------------- |
| `include/aigen_parquet.h`         | Codec 7 constant                               |
| `src/aigen_parquet_write.c`       | Raw LZ4 block compressor and codec dispatch    |
| `src/aigen_parquet.c`             | Checked LZ4 block decoder and codec admission  |
| `src/aigen_parquet_write_bench.c` | Explicit `adaptive_mixed_lz4` strategy         |
| `tests/test_parquet_write.c`      | Codec 7 roundtrip cases at two row-group sizes |

### Verification gates

- `make test` passes including codec 7 roundtrip.
- Remote `test_parquet_write` passes; DuckDB 2.0.1 reads LZ4 output and
  matches the exact Q6 sum/count in the 5-round probe.
- Receipt: `docs/receipts/parquet-lz4-probe-2026-12-25/ab-parquet-write-sf2.json`.
- `code-lint`, `make lint-docs`, `check-public-tree.py` pass.
