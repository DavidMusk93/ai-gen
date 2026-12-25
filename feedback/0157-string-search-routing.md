---
id: "0157"
title: "String search acceleration: data-sampled anchor scan, word kernels and optional row-signature search index with exact fallback"
status: done
priority: P0
area: [fullchain, string, like, search, index, routing, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Reduce string predicate and formatting overhead by measuring string data, modeling literal patterns as small programs or row signatures, and dynamically routing filters to word, contiguous-buffer SIMD or optional indexed kernels while preserving exact fallback."
compat: "Adds word-width constant string compares, inline anchored LIKE, a host column LIKE kernel with contiguous-buffer anchor scanning, an optional AISX0001 row-signature search index sidecar, profile modes 4/5, framework facts/rule/regime and tests; default full-chain semantics and same-input protocol are unchanged, and the indexed slice is explicitly separate."
---

# String search acceleration

## Summary

The Databricks Search Optimization lesson is a data/model/route loop: measure
string distributions, model selective search as a compact index or pattern
program, and skip work only when an exact fallback preserves correctness.

This round applies that loop to ai-gen string paths:

- Word-sized 8/4/2/1-byte unaligned compares replace byte-by-byte chains for
  constant string equality, `STARTS`/`ENDS` and anchored single-segment LIKE.
- Simple LIKE filters route to a host column kernel instead of per-row JIT
  calls; pattern shape selects exact, affix or literal-program evaluation.
- For dense ordered string slices and unanchored patterns, a sampled anchor
  selects the rarest literal; when at most 25% of sampled rows contain it, the
  host scans the mapped raw byte range once with AVX2/SSE2 and maps hits to
  rows before exact verification. Underscore patterns and dense anchors keep
  the per-row exact path.
- An optional `AISX0001` sidecar stores 128-bit 4-gram Bloom signatures per
  row. Queries with literal segments of at least five bytes check masks before
  exact verification; missing, stale, short-segment or unsupported cases fall
  back to the buffer/per-row path.
- Short group string keys use length-class inline hash and equality routing;
  longer keys keep the host hash/key-equal path.
- Profile modes 4 (host string kernel) and 5 (indexed search kernel) feed the
  framework rule/regimes `filter_string_like_kernel`,
  `string_like_kernel_routed` and `search_index_kernel_routed`.

The indexed route is a storage-optimization slice and is recorded separately
from the fair same-input full-chain protocol.

### Measured data and routing

| Data fact                                               | Value                            |
| ------------------------------------------------------- | -------------------------------- |
| q13 orders `o_comment` rows / raw bytes (SF2)           | 3,000,000 / 192,618,361          |
| `o_comment` unique values in 500k sample                | 497,633 (~99.5% unique)          |
| `o_comment` typical length                              | 55-69 bytes                      |
| sample `LIKE '%special%requests%'` match rate           | 5,379 / 500,000 (1.08%)          |
| sample `special` / `requests` row frequency (1M rows)   | 9.27% / 15.09%                   |
| `lineitem` shipmode + shipinstruct unique values (500k) | 11                               |
| `lineitem` returnflag + linestatus unique values (500k) | 5                                |
| `orders` orderpriority unique values (500k)             | 5                                |
| `part` brand + type unique values (400k)                | 175                              |
| `customer` phone unique values (300k)                   | 300,000 with 7 two-char prefixes |

Low-cardinality string filters already use 1-3 word compares; a single-pass
dictionary encode does not amortize, so no dictionary pass was added. High
cardinality free text is the expensive target.

| Pattern / data shape                                  | Route                                           | Fallback                   |
| ----------------------------------------------------- | ----------------------------------------------- | -------------------------- |
| Constant EQ/NE/STARTS/ENDS (length 1-17)              | Inline 8/4/2/1-byte unaligned loads             | Generic JIT compare        |
| LIKE exact or one anchored literal                    | Inline length + word affix compare              | Per-row program            |
| Simple LIKE, unanchored, sampled anchor matches <=25% | Mapped-buffer anchor scan + exact check         | Per-row host scan          |
| Dense scan, literal segments >=5, valid sidecar       | Row-signature masks + exact check               | Buffer then per-row route  |
| Underscore / unsupported pattern                      | Exact backtracking program                      | JIT fallback               |
| Group string key len 0/1/2/4/8                        | Inline hash and stored-key length-class compare | Host string hash/key-equal |

The routing depends on pattern shape, sampled data rate, slice ordering and
index metadata, never on query identity. `AIGEN_SEARCH_INDEX_DIR` only selects
the sidecar route; when unset, the default same-input paths run.

### Results

| Slice / query                   | Previous            | This round          | Notes                                 |
| ------------------------------- | ------------------: | ------------------: | ------------------------------------- |
| q13 SF1 fair full chain         | 134.6 ms, 0.302323x | 103.0 ms, 0.225563x | exact, eligible                       |
| q13 SF2 fair full chain         | 258.7 ms, 0.283162x | 193.6 ms, 0.200905x | relMAD 0.0037 / 0.0026                |
| q13 SF2 profile filter node     | 110.4 ms (mode 1)   | 47.1 ms (mode 4)    | 57% lower filter node                 |
| q13 SF2 indexed slice           | n/a                 | 177.3 ms, 0.191221x | vs DuckDB 927.1 ms; separate protocol |
| q19 SF2 profile total           | 499.5 ms            | 487.3 ms            | filter 147.7 -> 142.2 ms              |
| q16 SF2 profile total           | 114.8 ms            | 109.5 ms            | part filter 7.7 -> 5.2 ms             |
| All 44 fair full-chain receipts | 0.140502-0.583367x  | 0.136386-0.617196x  | all exact, eligible, quiet-verified   |

Q13 orders field 2 index build: `3,000,000` rows, `48,000,064` bytes (24.9% of
raw), `1.030 s`; two-mask false-positive rate `61,386 / 3,000,000` (2.05%).

The index is bound to raw size, row count, field index/count and version;
stale metadata rejects open and falls back.

The same-input q13 win is bounded by the fixed ~88 ms raw scan and ~42 ms
group/join; Databricks sees larger end-to-end gains on 1 TB tables because its
prebuilt index can skip reading most file data.

The separate sidecar slice shows the storage-optimization boundary without
mixing it into fair receipts.

### Verification gates

- Local `make test` passes including new `test_search_index`; remote
  `test_rel`, `test_rel_kernel`, `test_search_index`, `test_raw` pass.
- Remote `test-flow-tools` and `test-parquet-tools` pass.
- All 44 fair full-chain receipts refreshed at the new source digest; exact,
  eligible, quiet-verified, ratios `0.136386-0.617196` of DuckDB time; q13
  ratios `0.225563`/`0.200905` (SF1/SF2).
- SF2 profile suite: 22 cases, plan includes `string_like_kernel_routed`;
  q13 filter profile mode 4 at 47.1 ms.
- Indexed q13 slice receipt records exact answer, `same_input: false`,
  relMAD 0.0038 / 0.0047 and `aigen_over_duckdb=0.191221`.
- `code-lint` passes with zero findings for all changed sources, scripts,
  tests and design snippets; `make lint-docs`, `check-public-tree.py` and
  `git diff --check` pass.
- Changed-line coverage: 85.68% (718/838 executable changed lines, including the new search index module, CLI and tests).
- Fil-C gate remains blocked by the environment's missing
  `bits/libc-header-start.h`; the C sources still build cleanly with cc.

### Files

| Component                                                  | Role                                                              |
| ---------------------------------------------------------- | ----------------------------------------------------------------- |
| `src/aigen_rel.c`, `src/aigen_rel_codegen.c`               | Word kernels, LIKE shape routing, buffer scan and indexed check   |
| `src/aigen_rel_lane.c`                                     | Host route mode 4, indexed route mode 5 and sidecar open          |
| `include/aigen_search_index.h`, `src/aigen_search_index.c` | `AISX0001` builder/reader, signature masks and validation         |
| `src/aigen_search_index_bench.c`                           | Index build CLI                                                   |
| `tests/test_search_index.c`                                | Build/open/stale, superset, host/index filter and selection tests |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`  | String rule/regimes and facts                                     |
| `scripts/compare_rel_tpch.py`                              | `--index-dir` storage-optimized receipt mode                      |
| `docs/string-search.md`                                    | Data, model, routing table, results and commands                  |
