---
id: "0103"
title: "Parquet JIT vertical slice: minimal V1 reader, fused dictionary Q6 scan and feature-driven strategy"
status: done
priority: P1
area: [parquet, jit, codegen, scan, q6, dynamic-orchestration, features, benchmark, values]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Establish the first Parquet read vertical slice motivated by the Quixote battle: a pure-C Parquet V1 reader, a feature probe, a fused dictionary Q6 JIT kernel and an eager compact+flow baseline with paired DuckDB read_parquet receipts; also write the operating values into README and nmem"
compat: "Adds a new aigen_parquet core/lane/bench, synthetic fixtures, pyarrow tool tests, compare_parquet_q6 and auto-plan acceptance, plus refreshed suite receipts at a new source digest. Existing flow/join/Q6 contracts are unchanged. Parquet Q6 is plan-driven and not unmodified SQL text parsing, so TPC-H completeness remains 4 of 22 and general_sota stays false."
---

# Parquet JIT vertical slice: minimal V1 reader, fused dictionary Q6 scan and feature-driven strategy

## Summary

Motivation first: ai-gen is not a general SQL engine.

Its identity is JIT dynamic orchestration over admitted workload and data
features, and SQL plus Parquet read/write is the training and battle ground
toward the Quixote-style target of unmodified TPC-H SQL over

Parquet.

This round writes those operating values into README and nmem, records the
decision here, and adds the first Parquet read vertical slice for complete
TPC-H Q6 on the real DuckDB-exported `li_sf1.parquet` and

`li_sf2.parquet` files.

### Reader, feature probe and strategies

1. **Pure-C minimal Parquet V1 reader**: bounded Thrift compact footer/page
   parser, flat required-column admission, Snappy raw decompression, PLAIN and
   dictionary (PLAIN_DICTIONARY/RLE_DICTIONARY) pages, RLE/bit-packed hybrid
   index decoding, and exact conversion into the compact unsigned domains used
   by the flow engine. Unsupported codecs/encodings, nested or optional
   schemas, multi-data-page chunks, malformed metadata and invalid indices fail
   closed.
2. **Feature probe and dynamic selection**: per-column type, codec, page
   counts, dictionary cardinality, compressed/uncompressed bytes and encoding
   flags drive the recommendation. On lineitem Parquet the three predicate
   columns are dictionary-encoded (max dictionaries 2525/50/11) while
   `l_extendedprice` is plain double; the probe selects `fused_dict`, otherwise
   `eager_compact` is selected and both explicit strategies remain measurable.
3. **Fused dictionary JIT kernel**: prepare builds per-row-group dictionary
   predicate masks and discount weights; generated IR tests three index masks
   per row, converts extendedprice to cents only for passing rows and
   accumulates exact revenue atoms/count without materializing full columns.
4. **Eager baseline**: the same reader decompresses/RLE-decodes into compact
   AIGFLOW1 arrays and runs the existing native vector flow Q6 lane, so both
   arms pay Snappy and RLE decode; only eager materializes decoded columns and
   rescans them.
5. **Decoder attribution (diagnostic)**: the first unoptimized fused run
   measured 184.1 ms vs 206.7 ms eager and 116.7 ms DuckDB in an unquiet
   diagnostic receipt (`diagnostic-prefastpath-sf1.json`; not eligible). Perf
   attribution showed Snappy decompression 43.5% and index decode 15.6% of
   samples, with ~6M literals (mean 5.0 bytes) and ~6M copies (mean 5.8 bytes,
   offsets almost always >=8). Adding bounds-checked 8/16-byte literal and copy
   fast paths plus 4-byte bit-packed refill cut the fused timed path to 96.6 ms
   at SF1 and 193.0 ms at SF2 in the final paired receipts.

### Final paired Parquet Q6 receipts

`scripts/compare_parquet_q6.py` runs alternating paired visits of the
feature-driven `auto` arm (selected `fused_dict`), the explicit `eager` arm and
DuckDB 2.0.1 `read_parquet` SQL on core 47 with 11 rounds:

| Scenario | fused dict | eager compact | DuckDB read_parquet | fused / DuckDB | eager / fused | relMAD fused/DuckDB | receipts                                                                         |
| -------- | ---------: | ------------: | ------------------: | -------------: | ------------: | ------------------: | -------------------------------------------------------------------------------- |
| Q6 SF1   | 96.571 ms  | 123.389 ms    | 120.306 ms          | 0.802706       | 1.277705      | 0.0023/0.0109       | `docs/receipts/parquet-q6-vertical-slice-2026-12-19/compare-parquet-q6-sf1.json` |
| Q6 SF2   | 193.013 ms | 246.890 ms    | 225.977 ms          | 0.854130       | 1.279132      | 0.0010/0.0022       | `docs/receipts/parquet-q6-vertical-slice-2026-12-19/compare-parquet-q6-sf2.json` |

Both receipts are quiet-eligible and exact against the DuckDB oracle (SF1
revenue atoms 1231410782283, count 114160; SF2 atoms 2460935814185, count
227679).

The fused object is 1360 bytes with hash `96e9b8b4d0310fcf`; the eager flow
object is 1880 bytes with hash `7d101d61f096ee40`.

Timed scope: ai-gen includes Snappy decompression, RLE index decode and JIT
filter/aggregate over preloaded Parquet bytes; DuckDB read_parquet SQL
includes scan/decode/filter/ aggregate and SQL dispatch; process

startup, ai-gen compile/oracle/warmup and DuckDB connection warmup are
excluded for both. This is a plan-driven vertical slice, not unmodified SQL
text parsing.

### Refreshed multi-scenario TPC-H suite

Source digest `d931fb164cbb14c12462e5df8830e4ccac97f830805b2352cbd0d607d084aef8`
binds the refreshed suite in `docs/receipts/tpch-suite-parquet-2026-12-19/`
(core 47 single-thread, cores 47-50 four-thread Q3; 11 paired rounds):

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q1 SF1         | 5.867 ms      | 249.543 ms   | 0.023510 | 42.5x   |
| Q1 SF2         | 11.791 ms     | 502.549 ms   | 0.023462 | 42.6x   |
| Q3 full SF1 t1 | 8.779 ms      | 49.218 ms    | 0.178374 | 5.61x   |
| Q3 full SF2 t1 | 17.466 ms     | 100.554 ms   | 0.173695 | 5.76x   |
| Q3 full SF1 t4 | 2.576 ms      | 20.998 ms    | 0.122692 | 8.15x   |
| Q3 full SF2 t4 | 4.996 ms      | 37.949 ms    | 0.131640 | 7.60x   |
| Q4 SF1         | 8.274 ms      | 36.880 ms    | 0.224342 | 4.46x   |
| Q4 SF2         | 16.744 ms     | 72.048 ms    | 0.232395 | 4.30x   |
| Q6 SF1         | 3.078 ms      | 24.050 ms    | 0.127988 | 7.81x   |
| Q6 SF2         | 6.088 ms      | 46.805 ms    | 0.130071 | 7.69x   |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-parquet-2026-12-19/manifest.json`
reports 10 scenarios, zero unresolved, matching source digest, ten wins,
geometric mean 0.109130 (9.16x), worst 0.232395,

complete queries `[q1, q3, q4, q6]`, still **bounded-specialized-suite**
with `general_sota=false` (4 of 22).

The shifted ratios versus 0102 reflect the refreshed host snapshot on the
quieter core block; all receipts are eligible and exact.

## Architecture / Flow

```text
graph: flat
[Parquet footer + page headers: pure C Thrift compact parser] -> [feature probe: codec, encodings, dict cardinality]
[dict predicate columns + plain price] -> [fused: snappy + RLE indices + dictionary mask JIT kernel]
[plain/unsupported columns] -> [eager: snappy + RLE + dict gather -> compact AIGFLOW1 -> flow Q6 lane]
[fused kernel + eager baseline] -> [exact SUM/COUNT check vs reference and DuckDB read_parquet receipt]
```

## Extensibility notes

- The reader is column-name based and flat-required only; unsupported
  encodings, codecs, nested/optional schemas and DataPageV2 fail closed.
- The fused kernel takes a generic batch of dictionary-mask predicate indices,
  a plain double price column and a dictionary weight; query bounds live in
  the plan and prepare masks, so later TPC-H filters reuse the same lane.
- Snappy decompression, RLE decoding and index materialization stay in the
  timed read path for both strategies; prepare only parses metadata and
  dictionary values/masks, analogous to flow admission.
- The feature probe is the seam for dynamic orchestration: future rounds can
  choose column/row-group pruning, SIMD RLE decode, write-path encodings and
  multi-column plans from the same observed features.

## Code and receipt targets

| Target                                                                                                                       | Change                                                                                    |
| ---------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `include/aigen_parquet.h`, `src/aigen_parquet.c`                                                                             | Parquet V1 reader, Snappy/RLE/dictionary decode, feature probe, compact/eager conversion  |
| `include/aigen_parquet_lane.h`, `include/aigen_parquet_codegen.h`, `src/aigen_parquet_codegen.c`, `src/aigen_parquet_lane.c` | Fused dictionary JIT lane                                                                 |
| `src/aigen_parquet_bench.c`                                                                                                  | One-lane bench, oracle check, feature/strategy JSON and region perf                       |
| `tests/test_parquet.c`, `tests/test_parquet_kernel.c`, `tests/parquet_fixture.h`                                             | Synthetic Parquet fixtures, malformed fail-closed gates and exact kernels                 |
| `tests/test_parquet_tools.py`, `scripts/compare_parquet_q6.py`, `scripts/auto_plan.py`, `tests/test_auto_plan.py`            | Pyarrow two-row-group fixture, paired DuckDB read_parquet comparison and suite acceptance |
| `docs/receipts/parquet-q6-vertical-slice-2026-12-19/`                                                                        | Final SF1/SF2 paired receipts and diagnostic pre-fastpath receipt                         |
| `docs/receipts/tpch-suite-parquet-2026-12-19/`                                                                               | Refreshed 10-scenario suite manifest, comparisons and plan-suite                          |
| `README.md`, `feedback/README.md`, `feedback/0103-parquet-jit-vertical-slice.md`                                             | Values section, index row and this note                                                   |

## Verification gates

- Local and remote `make verify test`: pass, including synthetic Parquet
  reader/malformed/feature gates and exact C kernel checks.
- Remote Fil-C 0.686 `make test-filc`: pass for the Parquet core test as well as
  existing flow/plan/join gates.
- Remote `make test-lane`: pass, including 37 sorted merge cases and the new
  fused/eager Parquet kernel test; `make test-asan` pass after fixing a
  stack-lifetime bug in the lane host-target setup.
- Remote tools: `test-parquet-tools` (3 tests), `test-flow-tools`,
  `test-suite-tools` (14 auto-plan tests), `test-q6-tools` pass.
- Real SF1/SF2 paired Parquet Q6 receipts: exact, eligible, zero mapping
  growth, quiet verified; refreshed 10-scenario suite has zero unresolved and
  `matches_tree: true` at digest `d931fb164cbb14c12462e5df8830e4ccac97f830805b2352cbd0d607d084aef8`.
- Repository gates: `code-lint` on changed sources, `make lint-docs` via
  md-lint, `check-public-tree.py` clean, release builds and GitHub CI gates.

## Decision log

| Observation                                                                                                        | Decision                                                                                                                |
| ------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------------- |
| Quixote target requires Parquet read path beyond encoded SoA                                                       | Start with a minimal V1 reader fused Q6 vertical slice instead of a general engine                                      |
| Real lineitem Parquet has one dictionary page plus one data page per row group for the four Q6 columns             | Implement single-data-page chunks with fail-closed validation, and keep page iteration explicit                         |
| Dictionary predicate cardinalities are tiny (shipdate ~2525, quantity 50, discount 11) while price is plain double | Compute dictionary predicate masks in prepare and fuse mask test + rare price conversion in JIT                         |
| Same timed path must pay Snappy/RLE decode in both arms                                                            | Compare fused JIT against eager compact+flow baseline with identical decode work                                        |
| Perf attribution showed Snappy 43.5% and index decode 15.6% of samples                                             | Add bounds-checked 8/16-byte literal/copy fast paths and 4-byte bit-packed refill; final fused receipts win both scales |
| Fused beats eager by 1.28x on both scales and DuckDB read_parquet at 0.8027/0.8541                                 | Carry feature-selected fused strategy; keep eager as measured fallback and future plain-column path                     |
| Source digest changed with the new module and refreshed suite receipts                                             | Re-run the ten-scenario suite on quiet core block 47-50; record new digest and bounded verdict                          |

## Remaining Unknowns

- Parquet write-path optimization, multi-page chunks, optional/nested columns
  and other codecs/encodings remain future rounds.
- Fused kernel is scalar JIT IR first; SIMD RLE/bit-packed decode, narrower
  index streams/bitset passes, dictionary/row-group pruning and multi-column
  plans are future measured candidates.
- Unmodified SQL text parsing remains out of scope; TPC-H completeness stays
  4 of 22 and `general_sota` stays false.
