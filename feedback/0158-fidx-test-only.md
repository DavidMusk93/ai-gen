---
id: "0158"
title: "Use the user's fidx directly for index tests; remove custom signature index and unfair DuckDB index comparison"
status: done
priority: P0
area: [fullchain, string, index, fidx, testing, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Replace the weak bespoke signature index with the user's fidx library in a test-only adapter, while removing all index-vs-DuckDB comparison receipts and tooling."
compat: "Deletes AISX0001 files, profile mode 5/indexed facts, compare_rel_tpch --index-dir and search-optimized receipts; adds optional make target test-fidx requiring a fidx checkout; fair full-chain behavior and string kernels are unchanged."
---

# fidx test-only adapter and removal of unfair index comparison

## Summary

The previous round added a bespoke 128-bit 4-gram signature sidecar and
reported an indexed q13 DuckDB comparison. User direction:

- the homegrown index is weak; use the user's `fidx` library directly;
- comparing an indexed ai-gen arm with an unindexed DuckDB arm is unfair;
  test the index only and do not include its gains in any comparison.

This round therefore:

- deletes `include/aigen_search_index.h`, `src/aigen_search_index.c`,
  `src/aigen_search_index_bench.c`, `tests/test_search_index.c` and
  `docs/receipts/search-optimized-2026-12-25/`;
- removes `AIGEN_REL_SEARCH_INDEX_DIR` routing, profile mode 5,
  `aigen_rel_filter_like_indexed_rows`, indexed framework facts/regime and
  `compare_rel_tpch.py --index-dir`/`search-optimized-slice` branches;
- adds `tests/test_fidx.c` that uses the user's `fidx` writer/lookup/range
  API directly on ai-gen raw TSV slices;
- adds optional `make FIDX_DIR=<fidx checkout> test-fidx` targeting fidx
  revision `0097796dd49ffe1ac8513a255002b2b7716f68b8`; the default CI gate
  remains standalone and does not fetch external repositories;
- records only a test report with `protocol: test-only-no-duckdb-comparison`, zero
  DuckDB timings and zero speedup claims.

A later 0159 test restores the legacy signature implementation only under
`tests/legacy_signature_index.c` as a fixture head-to-head baseline; it does
not return to the engine or any DuckDB comparison.

The fair same-input string kernels from 0157 (word compares, inline anchored
LIKE, sampled-anchor contiguous buffer scan) remain in place and remain the
only string levers reflected in full-chain receipts.

## fidx adapter design

`tests/test_fidx.c` opens a 4,096-row fixture through `aigen_raw_open`, gets
`aigen_raw_slices` plus the mapped base, and builds one `.fidx` sidecar through
`fidx_col_writer_open`/`add`/`end`/`fidx_publish`.

It opens the sidecar with `fidx_open` and `fidx_column`, then predicates
through `fidx_lookup_blocks`, `fidx_and_blocks` and `fidx_emit_ranges`.

| Fixture column | fidx pipeline     | Probe                    | Exact rows | Candidate rows |
| -------------- | ----------------- | ------------------------ | ---------: | -------------: |
| `comment`      | `h(r)`            | `FIDX_EQ target-comment` | 16         | 65             |
| `phone`        | `h(sub(r, 0, 2))` | `FIDX_PREFIX 11`         | 1,024      | 1,105          |
| both           | EQ + PREFIX AND   | `fidx_and_blocks`        | 16         | 65             |

The fixture clusters `target-comment` in rows 2048-2063 and two-byte phone
prefixes in 1,024-row windows, so candidate blocks prune while still testing
zero false negatives.

Every emitted range is exact-verified against raw text; absent EQ/PREFIX keys
yield zero exact rows.

Unsupported PREFIX on a full-key `h(r)` pipeline returns `FIDX_UNAVAILABLE`
and is treated as no narrowing. Wrong source id, wrong column, wrong group row
count and a byte-flipped sidecar are rejected.

## Verification gates

- Local `make test` passes; local `make FIDX_DIR=../fidx-github test-fidx` passes.
- Remote `test_rel_kernel`, `test_rel`, `test_raw`, `test-flow-tools`,
  `test-parquet-tools` and `test-fidx` pass.
- `tests/test_fidx.c --report` writes `protocol: test-only-no-duckdb-comparison`,
  candidate counts, `false_negatives: 0`, `exact_oracle: true` and mismatch
  rejection flags; no DuckDB field or timing appears.
- Full-chain receipts are refreshed only for the new source digest; no
  index result is added to any receipt, README result or plan regime.
- `code-lint`, `md-lint`, `check-public-tree.py`, `git diff --check` pass;
  `tests/test_fidx.c` executable-line coverage is 83.46% (227/272).
- Fil-C gate remains blocked by the environment's missing Fil-C libc header
  path.

## Files

| Component                                                   | Role                                                           |
| ----------------------------------------------------------- | -------------------------------------------------------------- |
| `tests/test_fidx.c`                                         | Direct fidx sidecar build/lookup/range/exact verification test |
| `Makefile`                                                  | Optional `test-fidx` target with `FIDX_DIR`/`FIDX_REF`         |
| `.github/workflows/ci.yml`                                  | Clone pinned fidx revision and run `test-fidx`                 |
| `docs/fidx-test.md`                                         | Test-only integration contract and commands                    |
| `docs/receipts/fidx-index-test-2026-12-25/test-report.json` | Correctness-only test report                                   |
| Deleted AISX files and search-optimized receipts            | Removed custom index and unfair DuckDB index comparison        |
