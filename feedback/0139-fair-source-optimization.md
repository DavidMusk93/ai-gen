---
id: "0139"
title: "Input-aligned fair arm optimization: mmap typed raw source and query path"
status: done
priority: P1
area: [tpch, fairness, raw-source, tsv-sink, q2, q20, q21, optimization, mmap]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Close the gap exposed by the 0138 input-aligned fair arm by optimizing the generic raw TSV source and Q2/Q20/Q21 query loops while keeping identical input files, exact answers and the same timed source-query-sink protocol"
compat: "Changes only fair/ subtree, its tests, optimized receipts and docs; root include/src/scripts/tests/Makefile stay unchanged, so the 46-scenario encoded suite keeps digest 44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f. Optimized fair receipts bind fair_source_digest b01eb851102cb37cfd9b063b0379580be5d6312669e04f5edfa748f3ad5baf2c and binary SHA-256 3746bffeb8d0a7c0eeb21a90bb9ced125e5dcd487490a4c6cda416a4e0c957e6."
---

# Input-aligned fair arm optimization

## Summary

0138 established an honest input-aligned baseline: on identical raw TSV files
with source parse, query and sink timed, `ai-gen` was 1.043x-1.292x of DuckDB
time (slower).

Profiling showed the dominant cost was the generic raw source: `getline` plus
a temporary malloc/copy/free for every field, and one malloc per string field.

This round replaces that path with a whole-file mmap parser and typed column
fast paths, hoists row counts out of query loops, and removes one redundant
lineitem scan from Q21. The protocol, input files and exact answer checks are
unchanged.

All six optimized receipts are exact, quiet-eligible and faster than DuckDB:
`ai-gen` runs at 0.258x-0.324x of DuckDB time (3.09x-3.87x faster), a
3.5x-4.1x improvement over the 0138 baseline.

### Exploration 1 (accepted): generic mmap raw source

- `aigen_raw_open` now opens and maps the file instead of reading line by line;
  numeric-only tables use a read-only map, string tables use a private writable
  map with in-place NUL termination of string fields, and the source keeps the
  mapping alive until close.
- Typed parsers parse `i32`, `i64`, `f64`, `date`, `dec2` and `str` directly
  from mapped bytes without per-field temporary malloc/copy/free. Date parsing
  is unrolled and `dec2` has a two-decimal fast path.
- Row capacity is estimated from file size and first line length, with column
  growth fallback. A final unterminated string field is copied safely, empty
  files return zero rows, and malformed fields still return explicit errors.
- Hot numeric schemas (`I32,I32,I32/DEC2` and `I32,I32,DATE,DATE/DEC2`) use
  fixed-width typed row fast paths; the generic typed loop remains the fallback
  for all other schemas.

### Exploration 2 (accepted): query loop cleanup and rejected state packing

- Q2/Q20/Q21 loops now cache `aigen_raw_rows` outside per-row loops instead of
  making millions of API calls.
- Q21 drops its separate lineitem validation/max-order pass and reuses the
  max order key from the orders scan, validating lineitem keys in the state
  build pass.
- Q20 and Q2 keep their exact argmin/threshold/filter logic; their source load
  dominates and row-count hoisting removes avoidable calls.
- Rejected experiment: packing Q21 per-order state into one 12-byte struct
  measured 400.7 ms versus 379.3 ms with the four compact arrays at SF1, so the
  packed struct was reverted. The per-field parse work, not state layout, was
  the real bottleneck.

## Architecture / Flow

```text
+-------------------------------------+
| layer: same raw TSV input           |
| full-cardinality files + manifest   |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: mmap typed source            |
| direct parse -> typed column arrays |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: Q2/Q20/Q21 kernels + sink    |
| hoisted loops -> canonical TSV      |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: paired receipts              |
| exact rows, quiet, 11 rounds        |
+-------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                       |
| ------------------------------------------------------ | ------------------------------------------------------------ |
| `fair/src/aigen_raw_source.c`                          | mmap source, direct typed parsers, numeric fast paths        |
| `fair/src/aigen_fair_bench.c`                          | hoisted row counts, removed redundant Q21 lineitem pass      |
| `fair/tests/test_raw.c`                                | empty, growth, unterminated-final-string and malformed tests |
| `docs/receipts/fair-input-aligned-opt-2026-12-23/`     | Six optimized receipts and six raw manifests                 |
| `docs/fair-tpch.md`, `README.md`, `docs/tpch-suite.md` | Updated fair-arm results and method notes                    |

## Verification gates

- `make -C fair clean test`: raw source/sink fixtures plus Q2/Q20/Q21 fixtures
  pass.
- Six remote comparisons use 11 alternating paired rounds with quiet checks
  before and after, relMAD <= 0.10 and exact row equality against the DuckDB
  oracle.
- `md-lint check` on changed docs, `make lint-docs`, `check-public-tree.py` and
  `git diff --check` pass.
- Root repository digest remains
  `44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f`;
  optimized receipts share fair digest
  `b01eb851102cb37cfd9b063b0379580be5d6312669e04f5edfa748f3ad5baf2c`.

## Results

Ratio is `aigen / duckdb`; below 1 means `ai-gen` is faster.

| Query | Scale | Baseline ai-gen | Optimized ai-gen | DuckDB      | Optimized ratio | Gain vs baseline | relMAD (ai / duck) | Exact |
| ----- | ----- | --------------: | ---------------: | ----------: | --------------: | ---------------: | ------------------ | ----- |
| Q2    | SF1   | 173.772 ms      | 48.944 ms        | 167.086 ms  | 0.292924        | 3.55x            | 0.00244 / 0.02162  | true  |
| Q2    | SF2   | 349.564 ms      | 99.413 ms        | 327.950 ms  | 0.303136        | 3.52x            | 0.00349 / 0.01785  | true  |
| Q20   | SF1   | 1581.014 ms     | 381.337 ms       | 1215.908 ms | 0.313623        | 4.15x            | 0.00306 / 0.00602  | true  |
| Q20   | SF2   | 3160.444 ms     | 810.591 ms       | 2501.280 ms | 0.324070        | 3.90x            | 0.00361 / 0.00355  | true  |
| Q21   | SF1   | 1559.455 ms     | 379.251 ms       | 1467.792 ms | 0.258382        | 4.11x            | 0.00425 / 0.00322  | true  |
| Q21   | SF2   | 3151.728 ms     | 824.849 ms       | 3026.403 ms | 0.272551        | 3.82x            | 0.00376 / 0.00946  | true  |

Source parsing remains the largest component: the fair path still parses
24.0-435.7 MiB of raw TSV and scans 6.0M/12.0M `lineitem` rows per run, while
the encoded suite times 0.011-0.022 ms over 186-4,141 pre-closed rows.

## Decision log

| Observation                                                      | Decision                                                        |
| ---------------------------------------------------------------- | --------------------------------------------------------------- |
| 0138 baseline was 1.043x-1.292x DuckDB; source dominated CPU     | Replace getline + per-field malloc with mmap typed parser       |
| String fields only need termination; numeric fields need no copy | Read-only maps for numeric tables, private writable for strings |
| Generic loop still paid per-field type/loop overhead             | Add fixed numeric schema fast paths with generic fallback       |
| Packed Q21 order-state struct measured 400.7 ms vs 379.3 ms      | Reject struct packing; keep separate compact arrays             |
| Optimized receipts are 0.258x-0.324x DuckDB, exact/eligible      | Update fair docs; keep baseline receipts and root digest intact |

## Remaining Unknowns

- Only Q2/Q20/Q21 at SF1/SF2 single-thread are covered; the other 19 query
  shapes have no fair-arm receipt yet.
- `ai-gen` still implements these queries as hand-written kernels over generic
  source/sink primitives rather than a SQL parser, planner or JIT.
- Measurements use warm page-cache files on the same host; cold storage IO is
  not part of the paired protocol.
- Source parsing remains the dominant cost, so typed string parsing, sink
  buffering or further kernel specialization could move the fair ratios again.
