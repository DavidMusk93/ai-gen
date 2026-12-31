---
id: "0239"
title: "W79: parallel eager raw scanner for large scan nodes"
status: done
priority: P1
area: [raw, scan, parallel, cache, pipeline]
created: 2026-12-31
updated: 2026-12-31
target_gain: "CORRECTED BY W80: unconditional parallel eager raw parsing was not thread-aligned with DuckDB threads=1 and the old CPU metric counted only the main thread under single-core taskset; default is now serial and parallel is opt-in via AIGEN_RAW_THREADS. See 0240-w80-fairthreads.md."
compat: "Row order, slice offsets, CR stripping, error line/column text and table capacity are preserved; small files and clang/filc builds use the serial parser, and thread-creation failure falls back to inline chunk parsing."
---

# W79: parallel eager raw scanner for large scan nodes

> **Correction (W80):** The v41 q13/q16 CPU gains below were measured with
> CLOCK_THREAD_CPUTIME_ID (main thread only) and taskset -c 10 (single core),
> so they are not a valid CPU improvement. Multi-thread eager scan is now
> opt-in via AIGEN_RAW_THREADS; see 0240-w80-fairthreads.md for aligned
> wall/total-CPU/maxRSS receipts and DuckDB threads=1 vs threads=8 results.

## Summary

- W77/W78 perf profiles showed eager raw_open_impl still dominates unfused
  scans: q16 part/partsupp scans (~142 ms) and q13 orders scan (~37 ms).
- W79 splits eager files >=1 MiB at newline boundaries, counts rows per chunk
  with an SSE2 newline scan, computes row bases, and parses chunks in parallel
  with pthread workers writing disjoint slices into shared column buffers.
- v41 clean host (128 cores, taskset -c 10): SF1 q13 78.60 -> 64.30 ms
  (-18.19%, 11 rounds); SF10 q16 369.65 -> 307.87 ms (-16.71%, 5 rounds);
  q1/q6/q19/q21/q22 stay within noise (+0.14/-0.25/-0.27/+0.20/+0.23%).
- Final local normal binary SHA-256:
  1332de566212abae1ba20a1a115815346dd2e9e1b875c46a2445ec8c77cfb36a.
- Changed instrumented executable C lines covered 18/18 (100.0%); new
  parallel fixture exercises multi-chunk parsing, final no-newline row and
  global error line reporting.

## Geometry

```text
+-------------------------------+
| eager raw file >= 1 MiB       |
+-------------------------------+
                |
                v
+-------------------------------+
| newline split + SSE2 row count|
+-------------------------------+
                |
                v
+-------------------------------+
| parallel chunk parse          |
| disjoint row slices + offsets |
+-------------------------------+
```

## Evidence

| Check                  | Result                               |
| ---------------------- | ------------------------------------ |
| v41 SF1 q13 total CPU  | 78.60 -> 64.30 ms (-18.19%)          |
| v41 SF10 q16 total CPU | 369.65 -> 307.87 ms (-16.71%)        |
| v41 SF1 q1 total CPU   | 267.63 -> 268.02 ms (+0.14% neutral) |
| v41 SF1 q6 total CPU   | 147.90 -> 147.53 ms (-0.25% neutral) |
| v41 SF1 q19 total CPU  | 188.96 -> 188.45 ms (-0.27% neutral) |
| v41 SF1 q21 total CPU  | 270.35 -> 270.89 ms (+0.20% neutral) |
| v41 SF1 q22 total CPU  | 44.94 -> 45.05 ms (+0.23% neutral)   |
| Changed-line coverage  | 18/18 (100.0%)                       |

## Decision log

| Observation                                 | Decision                                                   |
| ------------------------------------------- | ---------------------------------------------------------- |
| Eager raw scans dominate q13 and q16        | Parallelize raw_open_impl for big files                    |
| File is row-delimited TSV                   | Split only at newline boundaries                           |
| Output columns need deterministic row order | Prefix-sum SSE2 newline counts                             |
| Error line numbers must stay global         | Per-chunk row_base line base + choose earliest chunk error |
| Small files / filc portability              | Serial fallback below 1 MiB and clang                      |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- Added 60k-row parallel fixture covering 1.2 MiB multi-chunk parse, no-newline
  final row and global error line/column reporting.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- All six SF1 outputs and SF10 q16 exact outputs matched baseline.

## Boundaries and next

- Parallel eager scan is GCC/Linux only; clang/filc and files below 1 MiB use
  the identical serial range parser. Thread creation failure falls back inline.
- Next: evaluate chunk-size scheduling and apply skip-run batching to the
  remaining eager mixed-type scan nodes.
