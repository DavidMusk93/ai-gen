---
id: "0157"
title: "String search acceleration: data-sampled anchor scan and word kernels for fair full-chain filters"
status: done
priority: P0
area: [fullchain, string, like, routing, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Reduce string predicate overhead by measuring string data, modeling literal patterns as small programs, and dynamically routing filters to word or contiguous-buffer SIMD kernels while preserving exact fallback."
compat: "Adds word-width constant string compares, inline anchored LIKE, a host column LIKE kernel with contiguous-buffer anchor scanning, profile mode 4, framework facts/rule/regime and tests; default full-chain semantics and same-input protocol are unchanged. The initial custom signature index was removed in 0158."
---

# String search acceleration (fair string kernels)

## Summary

The Databricks Search Optimization lesson is a data/model/route loop: measure
string distributions, model selective search as a small pattern program, and
skip work only when an exact fallback preserves correctness.

This round applies that loop to ai-gen's same-input string paths:

- Word-sized 8/4/2/1-byte unaligned compares replace byte-by-byte chains for
  constant string equality, `STARTS`/`ENDS` and anchored single-segment LIKE.
- Simple LIKE filters route to a host column kernel instead of per-row JIT
  calls; pattern shape selects exact, affix or literal-program evaluation.
- For dense ordered string slices and unanchored patterns, a sampled anchor
  selects the rarest literal; when at most 25% of sampled rows contain it, the
  host scans the mapped raw byte range once with AVX2/SSE2 and maps hits to
  rows before exact verification. Underscore patterns and dense anchors keep
  the per-row exact path.
- Group string keys route to the host length-class hash and equality helpers;
  inline switch IR was removed in 0159 after it increased q16 JIT compile time.
- Profile mode 4 feeds the framework rule/regime `filter_string_like_kernel`
  and `string_like_kernel_routed`.

A custom row-signature index and its DuckDB sidecar comparison were later
found weak and unfair; both were removed in 0158. Index testing now uses the
user's `fidx` library directly and stays outside every comparison.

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
| Underscore / unsupported pattern                      | Exact backtracking program                      | JIT fallback               |
| Group string key len 0/1/2/4/8                        | Inline hash and stored-key length-class compare | Host string hash/key-equal |

The routing depends on pattern shape, sampled data rate and slice ordering,
never on query identity.

### Results

| Slice / query                   | Previous            | This round          | Notes                               |
| ------------------------------- | ------------------: | ------------------: | ----------------------------------- |
| q13 SF1 fair full chain         | 134.6 ms, 0.302323x | 102.3 ms, 0.227032x | exact, eligible                     |
| q13 SF2 fair full chain         | 258.7 ms, 0.283162x | 191.6 ms, 0.207917x | relMAD 0.0049 / 0.0064              |
| q13 SF2 profile filter node     | 110.4 ms (mode 1)   | 47.0 ms (mode 4)    | 57% lower filter node               |
| q19 SF2 profile total           | 499.5 ms            | 490.5 ms            | filter 147.7 -> 142.5 ms            |
| q16 SF2 profile total           | 114.8 ms            | 111.4 ms            | part filter 7.7 -> 5.1 ms           |
| All 44 fair full-chain receipts | 0.140502-0.583367x  | 0.140595-0.562564x  | all exact, eligible, quiet-verified |

The same-input q13 win is bounded by the fixed ~88 ms raw scan and ~42 ms
group/join. No index result is included in any table or receipt.

### Verification gates

- Local `make test` passes; remote `test_rel`, `test_rel_kernel`, `test_raw`
  pass; remote `test-flow-tools` and `test-parquet-tools` pass.
- All 44 fair full-chain receipts refreshed at the new source digest; exact,
  eligible, quiet-verified, ratios `0.140595-0.562564` of DuckDB time.
- SF2 profile suite: 22 cases, plan includes `string_like_kernel_routed`;
  q13 filter profile mode 4 at 47.1 ms.
- `code-lint` passes with zero findings for changed sources, scripts and
  tests; `make lint-docs`, `check-public-tree.py` and `git diff --check` pass.
- Fil-C gate remains blocked by the environment's missing Fil-C libc header
  path; the C sources still build cleanly with cc.

### Files

| Component                                                 | Role                                                              |
| --------------------------------------------------------- | ----------------------------------------------------------------- |
| `src/aigen_rel.c`, `src/aigen_rel_codegen.c`              | Word kernels, LIKE shape routing and contiguous buffer scan       |
| `src/aigen_rel_lane.c`                                    | Host route mode 4                                                 |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | String rule/regime and facts                                      |
| `docs/string-search.md`                                   | Data, model, routing table, results and commands                  |
| `feedback/0158-fidx-test-only.md`                         | Replaces the removed custom index with test-only fidx integration |
