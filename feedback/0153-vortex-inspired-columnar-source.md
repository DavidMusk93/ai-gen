---
id: "0153"
title: "Vortex-inspired lightweight columnar source slice: 8K zone blocks, FoR+bitpack segments and late price decode"
status: done
priority: P1
area: [source, format, vortex, bitpack, zone-map, mmap, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Turn Vortex format lessons into a measured Q6 columnar source vertical slice: lightweight FoR+bitpack encodings, zone maps, mmap zero-copy and compressed-domain predicate evaluation with late materialization."
compat: "Adds a standalone AIGV0001 source format, reader/writer, benchmark and paired DuckDB comparison; raw TSV same-input full-chain protocol is unchanged."
---

# Vortex-inspired lightweight columnar source slice

## Summary

The Vortex design study identified three levers for ai-gen's source path:
logical blocks with zone statistics, lightweight composable encodings instead
of opaque page compression, and evaluating predicates on encoded values.

Payload decoding is deferred until after predicate selection.

This round adds a standalone Q6 columnar source slice (`AIGV0001`) with:

- 8,192-row logical blocks and per-column min/max zone statistics;
- frame-of-reference plus bit-packed segments (zero-width support for
  constants) with 8-byte tail padding for branchless bit extraction;
- a footer directory validated at open, including width, payload-length
  formula, block row sums and exact file coverage;
- mmap zero-copy reads and direct predicate evaluation on bit-packed
  shipdate/quantity/discount values;
- late price decoding: only rows passing the Q6 predicate read price bits.

The same-input raw TSV full-chain path stays the fairness baseline; this slice
is compared against DuckDB `read_parquet` on the same four-column SNAPPY
Parquet copy.

### Results

| Scenario                 | ai-gen scan | DuckDB     | ratio    | ai-gen bytes | DuckDB bytes | bytes ratio |
| ------------------------ | ----------: | ---------: | -------: | -----------: | -----------: | ----------: |
| Q6 SF2 (11,997,996 rows) | 70.887 ms   | 207.163 ms | 0.342179 | 69,187,757   | 103,686,782  | 0.667277    |

- Encode time is 190.408 ms for 69.19 MB; open+scan median is 70.887 ms.
- Zone maps pruned 0 blocks on unsorted lineitem data; the win comes from
  narrower bit-packed payloads (shipdate/quantity/discount/price widths derived
  from each block's value range) and late selected-row price decoding.
- Receipt: `docs/receipts/vortex-source-2026-12-25/compare-vortex-source-sf2.json`.

### Design

| Component                                                    | Role                                                                 |
| ------------------------------------------------------------ | -------------------------------------------------------------------- |
| `include/aigen_vortex_source.h`, `src/aigen_vortex_source.c` | Format writer/reader, footer validation, zone pruning and Q6 scan    |
| `src/aigen_vortex_source_bench.c`                            | `write` / `scan` benchmark CLI without LLVM dependency               |
| `tests/test_vortex_source.c`                                 | Roundtrip, exact sum/count, zone pruning and zero-width column tests |
| `scripts/compare_vortex_source.py`                           | Alternating paired DuckDB comparison and receipt writer              |

### Verification gates

- `make test` passes including `test_vortex_source`.
- Remote `test_vortex_source` passes on v41.
- Paired receipt exact sum/count matches DuckDB oracle; host quiet verified;
  relative MAD 0.00159 (ai-gen) / 0.00801 (DuckDB), eligible true.
- `code-lint`, `make lint-docs`, `check-public-tree.py`, `git diff --check` pass.
