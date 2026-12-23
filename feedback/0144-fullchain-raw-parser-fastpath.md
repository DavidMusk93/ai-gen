---
id: "0144"
title: "Native full-chain raw parser fast path: single-pass fields, SWAR line count and huge-page arrays"
status: done
priority: P1
area: [fullchain, raw-source, parser, swar, hugepage, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Cut the dominant raw TSV parse cost across all 22 TPC-H queries without changing exact semantics or the paired full-chain protocol"
compat: "Rewrites the raw TSV parser loop, numeric/date scanners, newline counter and large column allocation in src/aigen_raw.c; source digest changes and all 44 full-chain plus suite/Parquet receipts are refreshed."
---

# Native full-chain raw parser fast path: single-pass fields, SWAR line count and huge-page arrays

## Summary

Profiling SF2 full-chain runs showed raw TSV parsing was 60-95% of execute
time on most queries, not the relational pipeline. The raw source now uses:

- one forward pass per row with type-specific digit/date parsers consuming
  delimiters directly, eliminating per-field and per-newline `memchr` calls;
- overflow-safe numeric parsers without per-digit division or shifted
  digit checks;
- a 64-byte SWAR newline counter using multiply-shift byte sums instead of
  the libgcc popcount helper;
- anonymous `mmap` plus `MADV_HUGEPAGE` for large column arrays, reducing
  SF2 lineitem minor faults from about 87k to about 6k.

All 44 SF1/SF2 receipts remain exact and eligible; ratios moved from
0.454255-0.777122 to 0.279203-0.753317
of DuckDB time (1.327x-3.582x faster).

### Exploration 1 (accepted): locate raw parse dominance

- A standalone profile harness timed raw scan opens separately from the
  relational pipeline: q6 SF2 execute 1031 ms with 989 ms raw parse; q12
  1728 ms with 1487 ms; q1 1956 ms with 1435 ms; q9 2109 ms with 1695 ms.
- `perf report` showed `aigen_raw_open` at ~74% and libgcc
  `__popcountdi2` at ~9% on q6; minor page faults were ~87k.

### Exploration 2 (accepted): single-pass field parser

- `src/aigen_raw.c`: precompute field type/target arrays once per open; scan
  strings once to tab/newline; parse DEC2/I32/I64/DATE directly to their
  delimiter; validate exact field counts and CRLF as before.
- Added parser tests for signed leading zeros, INT64_MAX/MIN decimals,
  overflow rejection, extra fraction digits and a 100-line SWAR fixture.

### Exploration 3 (accepted): line count and page faults

- Replaced per-word popcount with a 64-byte SWAR accumulator and one
  multiply-shift byte sum per 64 bytes.
- Large column arrays use `mmap(MAP_PRIVATE|MAP_ANONYMOUS)` with
  `madvise(MADV_HUGEPAGE)`; fallback is `malloc` for small arrays.

## Architecture / Flow

```text
+--------------------------------------+
| layer: raw TSV bytes                 |
| single forward pass + SWAR counting  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: exact column atoms            |
| i32/i64/dec2/date/str slices         |
| huge-page value arrays               |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: same relational JIT pipeline  |
| exact answers and paired receipts    |
+--------------------------------------+
```

## Code and receipt targets

| Target                                                                                                  | Change                                                                           |
| ------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| `src/aigen_raw.c`                                                                                       | Single-pass fields, fast numeric/date parsers, SWAR line count, huge-page arrays |
| `tests/test_raw.c`                                                                                      | Extreme numeric, overflow, precision and 100-line fixtures                       |
| `docs/receipts/native-fullchain-rawopt-2026-12-23/`                                                     | 44 refreshed full-chain receipts and manifests                                   |
| `docs/receipts/tpch-suite-native-rawopt-2026-12-23/`, `docs/receipts/parquet-native-rawopt-2026-12-23/` | Refreshed suite and Parquet receipts                                             |

## Verification gates

- `make test` (local): all C suites including expanded raw parser tests pass.
- Remote `build/test_rel_kernel` and `build/test_raw` pass.
- Remote comparator guard tests pass.
- Code-lint: changed C files report `code-lint/v1` pass with zero findings.
- Changed-line coverage: 253/286 executable changed C lines (88.46%)
  measured with gcov over raw/rel/kernel tests and 22-query SF1 smoke.
- Paired full-chain receipts: 11 alternating quiet-core rounds for all 22
  queries at SF1/SF2; all 44 exact, eligible, quiet-verified.
- Refreshed suite receipts at digest `ace8c9399d096fa2c115aa409a43a30144a682d3a4adc882cf6dcd4a4d30774d`: 46 scenarios, 22 queries,
  0 unresolved, 46 wins, worst 0.406610, geomean 0.029691
  (33.68x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.235507/0.255114, write 0.287451/0.286339.
- Documentation and public tree: `make lint-docs`, `check-public-tree.py`,
  `git diff --check`.

## Results (SF2 before vs after)

| Query | Old ai-gen ms | Old ratio | New ai-gen ms | New ratio | Speedup vs old |
| ----- | ------------: | --------: | ------------: | --------: | -------------: |
| Q1    | 1956.4        | 0.4981    | 1354.9        | 0.3463    | 1.44x          |
| Q2    | 157.7         | 0.4722    | 121.3         | 0.3672    | 1.30x          |
| Q3    | 1477.2        | 0.5197    | 928.3         | 0.3300    | 1.59x          |
| Q4    | 1371.9        | 0.5885    | 905.3         | 0.3874    | 1.52x          |
| Q5    | 1388.8        | 0.5163    | 920.0         | 0.3431    | 1.51x          |
| Q6    | 1038.8        | 0.4543    | 637.5         | 0.2797    | 1.63x          |
| Q7    | 1944.6        | 0.6310    | 1329.6        | 0.4371    | 1.46x          |
| Q8    | 1639.0        | 0.5194    | 1072.4        | 0.3402    | 1.53x          |
| Q9    | 2109.6        | 0.5250    | 1439.8        | 0.3642    | 1.47x          |
| Q10   | 1260.4        | 0.4685    | 864.1         | 0.3216    | 1.46x          |
| Q11   | 148.4         | 0.4836    | 102.5         | 0.3331    | 1.45x          |
| Q12   | 1728.0        | 0.4752    | 1154.6        | 0.3158    | 1.50x          |
| Q13   | 657.1         | 0.7113    | 662.5         | 0.7056    | 0.99x          |
| Q14   | 1101.2        | 0.4741    | 695.7         | 0.2971    | 1.58x          |
| Q15   | 1106.0        | 0.4790    | 677.5         | 0.2925    | 1.63x          |
| Q16   | 201.4         | 0.7053    | 171.2         | 0.6038    | 1.18x          |
| Q17   | 1291.8        | 0.6568    | 974.0         | 0.4954    | 1.33x          |
| Q18   | 1527.3        | 0.5635    | 1053.5        | 0.3868    | 1.45x          |
| Q19   | 1562.6        | 0.4813    | 1291.1        | 0.3926    | 1.21x          |
| Q20   | 1249.7        | 0.5004    | 797.4         | 0.3208    | 1.57x          |
| Q21   | 2100.9        | 0.6978    | 1556.3        | 0.5150    | 1.35x          |
| Q22   | 211.6         | 0.5367    | 144.3         | 0.3662    | 1.47x          |

All 44 receipts are recorded in `docs/native-fullchain.md`.

## Decision log

| Observation                                                 | Decision                                                        |
| ----------------------------------------------------------- | --------------------------------------------------------------- |
| Raw parse was 60-95% of execute time                        | Optimize raw source first instead of per-query pipelines        |
| memchr per field/newline plus libgcc popcount burned cycles | Single forward parse, direct delimiter parsing, SWAR line count |
| 87k minor faults on SF2 lineitem arrays                     | Use huge-page mmap for large value arrays                       |
| Parser semantics had to stay strict                         | Keep exact overflow/field-count/CRLF checks and add raw tests   |

## Remaining Unknowns

- Group/join kernels and LIKE predicates are now a larger share of the
  remaining residual on Q13, Q16 and Q21; they are candidates for a future
  pipeline-focused optimization round.
- Group output allocation still scales with input row capacity and has no
  spill path.
- Huge-page hit rate depends on host THP madvise support; small arrays still
  use malloc.
