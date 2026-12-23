---
id: "0145"
title: "Native full-chain shared-buffer reader: one-pass scan, selection vectors, huge pages and compiled LIKE"
status: done
priority: P1
area: [fullchain, raw-source, shared-buffer, selection-vector, cache, like, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Cut remaining full-chain time across all 22 TPC-H queries by scanning each raw buffer once and sharing scanned columns through the JIT pipeline"
compat: "Changes raw parser scanning, relational filter selection buffers, huge-page table/scratch allocation and compiled LIKE descriptors; source digest changes and all 44 full-chain plus suite/Parquet receipts are refreshed."
---

# Native full-chain shared-buffer reader: one-pass scan, selection vectors, huge pages and compiled LIKE

## Summary

After the raw parser fast path, profiling showed three remaining generic
bottlenecks: raw parse still took about 91% of Q6 execute time, LIKE took
about 55% of Q13, and Q21 join/scratch allocation caused about 212k minor
page faults.

This round makes the scanned raw buffer a single shared input through the
pipeline and tightens the JIT-visible kernels:

- the raw reader scans the mapped TSV once without a newline-count prepass,
  locating tabs/newlines with 16-byte SSE2 masks and parsing exact byte
  ranges with fast date/i32/i64/dec2 paths;
- filter nodes emit a `uint64_t` physical-row selection instead of copying
  columns; project, join, group, top-N, digest and sink read the shared
  upstream columns through that map;
- large scan columns, table outputs, selections and join/group scratch
  arrays use anonymous `mmap` plus `MADV_HUGEPAGE`, cutting Q21 SF2 minor
  faults from about 212k to about 76k;
- constant LIKE patterns are compiled into per-expression LLVM globals and
  matched with SSE2 first-byte literal search instead of reparsing the
  pattern and calling libc memchr/memcmp for every row.

All 44 SF1/SF2 receipts remain exact, eligible and quiet-verified.

The ratio range moved from 0.279203-0.753317 to 0.248462-0.624338 of
DuckDB time (1.602x-4.025x faster), with every scenario improving and no
regression.

### Exploration 1 (accepted): profile after the raw parser fast path

- Timed-lane perf on SF2 showed `aigen_raw_open` at ~91% of Q6 execute
  (about 541 ms of 594 ms), `aigen_rel_like_bytes` at ~55% of Q13, and
  `aigen_raw_open` at ~46% of Q21 with ~212k minor faults during
  intermediate allocation.
- Q13 `%special%requests%` reparsed and rescanned the 13-byte pattern on
  every row and made repeated libc `memchr`/`memcmp` calls across comments.
- Q1 filter copied all selected columns into a fresh table before group
  aggregation; Q21/Q16 did the same for filter-to-join and filter-to-group
  edges.

### Exploration 2 (accepted): one-pass raw source scan

- `src/aigen_raw.c`: derive column capacity from `bytes / field_count + 1`
  instead of calling `count_lines`; remove the counting pass entirely.
- Scan 64-byte chunks with four SSE2 16-byte delimiter masks, iterate tab
  and newline bits directly, and process only projected fields.
- Add fixed-layout date parsing (SWAR digit validation plus month table),
  grouped four-digit unsigned parsing, and a fast positive two-fraction-digit
  decimal path; retain generic fallback for signs, long fields and edge
  cases.

### Exploration 3 (accepted): shared selection buffers and huge pages

- `src/aigen_rel_codegen.c` / `src/aigen_rel_lane.c`: lane filters allocate
  one selection vector and alias upstream column pointers; downstream
  kernels map logical rows to physical rows at load/copy sites.
- `aigen_rel_digest`, `aigen_rel_write_table`, top-N and the reference
  runner remain exact with or without a selection map.
- Large relational table columns and join/group scratch arrays use the
  shared huge-page allocator with malloc/calloc fallback.

### Exploration 4 (accepted): compiled LIKE descriptors

- `src/aigen_rel_codegen.c`: compile each constant LIKE pattern once at
  code generation time into an immutable `aigen_rel_like_program` emitted
  as a private LLVM global.
- `src/aigen_rel.c`: match percent-separated literal segments with an SSE2
  first-byte scan and inline short-literal comparison; underscore and
  over-eight-segment patterns keep the exact backtracking fallback.

## Architecture / Flow

```text
+--------------------------------------+
| layer: mapped raw TSV bytes          |
| one SSE2-delimited parse; no prepass |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: shared scan columns + rows    |
| selection vectors; huge-page arrays  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: JIT joins/groups/LIKE         |
| compiled LIKE globals; exact answers |
+--------------------------------------+
```

## Code and receipt targets

| Target                                                                                                        | Change                                                                        |
| ------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| `src/aigen_raw.c`                                                                                             | One-pass delimiter masks, capacity allocation, fast date/i32/i64/dec2 parsers |
| `include/aigen_rel.h`, `include/aigen_rel_exec.h`                                                             | Selection field, huge-page buffer helpers, compiled LIKE descriptor           |
| `include/aigen_rel_codegen.h`, `src/aigen_rel_codegen.c`                                                      | Selection-aware kernels, compiled LIKE globals, physical-row reads            |
| `src/aigen_rel.c`, `src/aigen_rel_lane.c`                                                                     | Huge-page table/scratch allocation, filter selection aliasing, LIKE matcher   |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c`                                             | Boundary, LIKE, chained-selection and filter-root fixtures                    |
| `docs/receipts/native-fullchain-sharedbuf-2026-12-23/`                                                        | 44 refreshed full-chain receipts and manifests                                |
| `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/`, `docs/receipts/parquet-native-sharedbuf-2026-12-23/` | Refreshed suite and Parquet receipts                                          |

## Verification gates

- `make test` (local): all C suites pass, including raw block/CRLF/date
  fixtures, LIKE cases and filter-root/chained selection kernels.
- Remote `build/test_raw`, `build/test_rel` and `build/test_rel_kernel` pass.
- Local ASAN/UBSAN runs for raw and relational tests pass.
- Remote comparator guard tests pass.
- Code-lint: all changed C/header/test files report `code-lint/v1` pass, 0 findings.
- Changed-line coverage: 564/601 executable changed C lines (93.84%) measured with gcov over raw/rel/kernel tests and 22-query SF1 smoke.
- Paired full-chain receipts: 11 alternating quiet-core rounds for all 22 queries at SF1/SF2; all 44 exact, eligible, quiet-verified.
- Refreshed suite receipts at digest `03326cefe2ac6e23fde964d0dc5cb4cedfc8fd5b98a4b4751732382684ddb142`: 46 scenarios, 22 queries, 0 unresolved, 46 wins, worst 0.399977, geomean 0.029537 (33.86x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.234035/0.255326, write 0.287012/0.286966.
- Documentation and public tree: `make lint-docs`, `check-public-tree.py`, `git diff --check`.

## Results (SF2 before vs after)

| Query | Old ai-gen ms | Old ratio | New ai-gen ms | New ratio | Speedup vs old |
| ----- | ------------: | --------: | ------------: | --------: | -------------: |
| Q1    | 1354.9        | 0.3463    | 1028.9        | 0.2634    | 1.32x          |
| Q2    | 121.3         | 0.3672    | 102.7         | 0.3137    | 1.18x          |
| Q3    | 928.3         | 0.3300    | 814.7         | 0.2898    | 1.14x          |
| Q4    | 905.3         | 0.3874    | 763.7         | 0.3270    | 1.19x          |
| Q5    | 920.0         | 0.3431    | 898.2         | 0.3340    | 1.02x          |
| Q6    | 637.5         | 0.2797    | 607.3         | 0.2667    | 1.05x          |
| Q7    | 1329.6        | 0.4371    | 1191.9        | 0.3861    | 1.12x          |
| Q8    | 1072.4        | 0.3402    | 1025.7        | 0.3214    | 1.05x          |
| Q9    | 1439.8        | 0.3642    | 1324.4        | 0.3288    | 1.09x          |
| Q10   | 864.1         | 0.3216    | 719.4         | 0.2679    | 1.20x          |
| Q11   | 102.5         | 0.3331    | 101.0         | 0.3304    | 1.01x          |
| Q12   | 1154.6        | 0.3158    | 916.4         | 0.2524    | 1.26x          |
| Q13   | 662.5         | 0.7056    | 344.6         | 0.3716    | 1.92x          |
| Q14   | 695.7         | 0.2971    | 591.6         | 0.2536    | 1.18x          |
| Q15   | 677.5         | 0.2925    | 653.4         | 0.2809    | 1.04x          |
| Q16   | 171.2         | 0.6038    | 153.9         | 0.5483    | 1.11x          |
| Q17   | 974.0         | 0.4954    | 859.9         | 0.4370    | 1.13x          |
| Q18   | 1053.5        | 0.3868    | 995.3         | 0.3615    | 1.06x          |
| Q19   | 1291.1        | 0.3926    | 892.5         | 0.2742    | 1.45x          |
| Q20   | 797.4         | 0.3208    | 711.9         | 0.2869    | 1.12x          |
| Q21   | 1556.3        | 0.5150    | 1447.1        | 0.4759    | 1.08x          |
| Q22   | 144.3         | 0.3662    | 128.4         | 0.3214    | 1.12x          |

All 44 receipts are recorded in `docs/native-fullchain.md`.

## Decision log

| Observation                                             | Decision                                                                           |
| ------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| Raw parse remained ~91% of Q6 execute after rawopt      | Scan mapped bytes once with SSE2 delimiter masks and capacity sizing               |
| Filters duplicated scan columns before join/group       | Emit physical-row selection vectors and share upstream columns                     |
| Q21 had ~212k minor faults from intermediate allocation | Allocate large table/selection/scratch arrays with huge-page mmap                  |
| Q13 LIKE took ~55% of execute                           | Compile constant LIKE patterns into LLVM globals and inline literal search         |
| Chained filters need stable selection ownership         | Store selections in table state; release selection separately from aliased columns |

## Remaining Unknowns

- Q16 and Q21 remain join/group/pipeline-bound after raw parsing; Q16 worst
  ratio is still 0.624338 at SF1.
- Q6 and Q1 remain raw-parse dominated; further gains need stronger typed
  parsing or scan/filter fusion.
- Group output allocation still scales with input row capacity and has no
  spill path.
- Huge-page hit rate depends on host THP madvise support; small arrays still
  use malloc/calloc.
