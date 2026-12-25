# String search acceleration: data, model and dynamic routing

This round applies the lakehouse search-optimization lesson to native
full-chain string paths: measure string data first, model literal patterns
as small search programs or row signatures, then route each filter to the
cheapest exact kernel.

Unsupported or stale cases fall back to the existing per-row path and every
candidate is verified exactly against raw text.

The same-input raw TSV full-chain protocol remains the fairness baseline. The
row-signature sidecar is a separate storage-optimization slice and is never
used by the fair full-chain receipts.

## Data observations

Measurements on SF2 raw exports:

| Data fact                                                       | Value                                    |
| --------------------------------------------------------------- | ---------------------------------------- |
| `orders.o_comment` rows / raw bytes (q13 SF2)                   | 3,000,000 rows / 192,618,361 bytes       |
| `o_comment` unique values in a 500k sample                      | 497,633 (~99.5% unique)                  |
| `o_comment` typical length                                      | 55-69 bytes                              |
| `o_comment LIKE '%special%requests%'` sample match rate         | 5,379 / 500,000 (1.08%)                  |
| `special` / `requests` single literal frequency in a 1M sample  | 9.27% / 15.09% of rows                   |
| `lineitem` shipmode + shipinstruct unique values in 500k sample | 11 (7 modes, 4 instructions)             |
| `lineitem` returnflag + linestatus unique values in 500k sample | 5                                        |
| `orders` orderpriority unique values in 500k sample             | 5                                        |
| `part` brand + type unique values in 400k sample                | 175                                      |
| `customer` phone values in 300k sample                          | 300,000 unique, 7 two-character prefixes |

Low-cardinality columns are already hot in word-width equality kernels, so a
per-scan dictionary encode pass would cost more than it amortizes for a
single filter.

High-cardinality free text is the expensive case: q13's `NOT LIKE` filter
spent about 110 ms per 3M rows before this round.

## Model

### Pattern program and literal kernels

`aigen_rel_like_compile_pattern` classifies a LIKE pattern into exact,
anchored prefix/suffix and a small list of literal segments. Codegen routes:

- exact and anchored single-segment LIKE to inline word-sized compares;
- constant string equality, `STARTS` and `ENDS` to 8/4/2/1-byte unaligned
  loads instead of one load/compare per byte;
- short group-key strings to length-class inline hash and equality routers;
- general LIKE programs to the host literal matcher.

The host matcher uses two-byte SSE2 candidate masks and word-sized literal
checks. For simple host-routed LIKE filters, a data-sampled anchor chooses the
rarest literal segment.

### Contiguous buffer anchor scan

When slices are dense, strictly ordered and the sampled anchor matches at most
25% of rows, the host column kernel scans the mapped raw byte range once for
the anchor literal and maps hits back to rows by slice offsets.

It then runs exact pattern verification only on candidate rows. AVX2 is
selected at runtime when available; SSE2 and scalar tails remain the fallback.
Underscore patterns and low-selectivity anchors keep the exact per-row path.

This is the same-input fair route. It removes per-row function/branch overhead
on long free-text columns while still reading only the captured raw TSV.

### Optional row-signature search index

Search optimization is modeled as an optional sidecar, separate from the fair
input protocol, enabled by `AIGEN_REL_SEARCH_INDEX_DIR`:

- Format `AISX0001`: 64-byte header (magic, rows, raw size, field index,
  field count, version) followed by 16 bytes per row.
- Each row stores a 128-bit Bloom signature over all 4-byte grams; the build
  also records field metadata and row count.
- A query builds masks for literal segments of at least five bytes. A row can
  match only if every required segment mask is a subset of its signature,
  because a matching row contains every 4-gram of every segment. Every
  signature hit is still verified exactly with the pattern program.
- Open validates magic, version, exact file size, row count, raw byte size and
  field metadata. Missing, stale, short-segment or unsupported patterns fall
  back to the buffer/per-row kernels.

Q13 orders field 2 index build: `3,000,000` rows, `48,000,064` bytes (24.9% of
the raw file), `1.030 s`. Two-mask index false positives measured `61,386 /
3,000,000` (2.05%), so exact verification sees few candidates.

## Dynamic routing table

| Observed shape                                       | Route                                              | Fallback                          |
| ---------------------------------------------------- | -------------------------------------------------- | --------------------------------- |
| Constant string EQ/NE/STARTS/ENDS (length 1-17)      | Inline word-width compare by constant chunks       | JIT generic compare               |
| LIKE exact or one anchored literal                   | Inline length + word affix compare                 | Per-row program                   |
| Simple LIKE filter, unanchored literal, sample <=25% | Contiguous mapped-buffer anchor scan + exact check | Per-row host scan                 |
| Simple LIKE filter, dense scan, segments >=5         | Optional signature sidecar masks + exact check     | Buffer then per-row route         |
| Underscore / unsupported pattern                     | Exact backtracking program                         | JIT fallback                      |
| Group string key length 0/1/2/4/8                    | Inline hash and length-class stored-key compare    | Host string hash and key equality |

The routing decision depends on data distributions (anchor sample rate, ordinal
slices), pattern shape (anchors, segment lengths, wildcards) and index
availability, never on a query name.

## Results

| Slice / query                   | Previous             | This round               | Notes                                   |
| ------------------------------- | -------------------: | -----------------------: | --------------------------------------- |
| q13 SF1 fair full chain         | 134.6 ms, 0.302323x  | 103.0 ms, 0.225563x      | Filter node 110.4 -> 47.1 ms at SF2     |
| q13 SF2 fair full chain         | 258.7 ms, 0.283162x  | 193.6 ms, 0.200905x      | exact, eligible, relMAD 0.0037 / 0.0026 |
| q13 SF2 indexed slice           | n/a (2.05% FA index) | 177.3 ms, 0.191221x      | Fair-vs-storage protocol split          |
| q19 SF2 profile total           | 499.5 ms             | 487.3 ms                 | filter 147.7 -> 142.2 ms                |
| q12 SF2 profile total           | 701.7 ms             | 701.7 ms                 | filter/group small string effects       |
| q16 SF2 profile total           | 114.8 ms             | 109.5 ms                 | part filter 7.7 -> 5.2 ms               |
| q1 SF2 profile total            | 866.7 ms             | 866.7 ms                 | short string group keys unchanged       |
| All 44 fair full-chain receipts | 0.140502-0.583367x   | 0.136386-0.617196x       | all exact, eligible, quiet-verified     |
| q13 SF2 indexed receipt         | n/a                  | 177.283 ms vs 927.115 ms | `fair_same_input: false`, exact oracle  |

The same-input q13 total improves by 24-29% because scan parse (~88 ms) and
group/join (~42 ms) dominate after the filter drops.

Databricks reports larger end-to-end speedups on 1 TB tables because an index
can skip raw file reads as well; here the fair route still scans every raw TSV
byte, and the separate sidecar slice demonstrates the storage boundary.

All paired receipts remain exact and quiet-host eligible. The indexed slice is
recorded under `docs/receipts/search-optimized-2026-12-25/` and is explicitly
marked not same-input.

## Files and commands

| Component                                                  | Role                                                              |
| ---------------------------------------------------------- | ----------------------------------------------------------------- |
| `src/aigen_rel.c`, `src/aigen_rel_codegen.c`               | Word kernels, LIKE shape routing, buffer scan, indexed host check |
| `src/aigen_rel_lane.c`                                     | Host column route, profile modes 4/5 and optional sidecar open    |
| `include/aigen_search_index.h`, `src/aigen_search_index.c` | `AISX0001` builder/reader, signature masks and strict validation  |
| `src/aigen_search_index_bench.c`                           | Offline sidecar build CLI                                         |
| `tests/test_search_index.c`                                | Roundtrip, stale rejection, superset property and exact filters   |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`  | String kernel and search-index regimes/candidate rule             |
| `scripts/compare_rel_tpch.py`                              | Optional `--index-dir` storage-optimized receipt mode             |

```bash
make build/test_search_index build/aigen_search_index_bench
./build/test_search_index
./build/aigen_search_index_bench build orders.tsv 2 3 search_dir/orders.f2.sidx
AIGEN_REL_SEARCH_INDEX_DIR=search_dir ./build/aigen_rel_bench raw/q13 q13 out.tsv
python3 scripts/compare_rel_tpch.py --query q13 --raw-dir raw/q13 \
  --bench build/aigen_rel_bench --rounds 11 --core 33 \
  --index-dir search_dir --out compare-q13-indexed-sf2.json
```
