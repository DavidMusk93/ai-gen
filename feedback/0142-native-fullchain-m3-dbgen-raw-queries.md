---
id: "0142"
title: "Native full-chain M3: dbgen raw TSV exports and ten more TPC-H plans"
status: done
priority: P1
area: [fullchain, raw-source, sink, relational, jit, string-group, decimal, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Extend the native plan-driven full-chain engine to 13 TPC-H queries with full raw TSV exports, exact answers and faster end-to-end duels than DuckDB at SF1/SF2"
compat: "Extends aigen_rel with STR group keys, DEC4/DEC6, boolean arithmetic/SUM and DIV_F64; adds ten declarative plans and export_native_raw.py. Root source digest changes again and refreshes suite/Parquet receipts."
---

# Native full-chain M3: dbgen raw TSV exports and ten more TPC-H plans

## Summary

M3 extends the generic relational engine and its raw-input protocol from
Q2/Q20/Q21 to 13 TPC-H queries:

- `aigen_rel` now supports string group keys with full `memcmp` compare and
  host byte hashing, exact `DEC4`/`DEC6` scaled types and sink formatting,
  `SUM` result-scale overrides, boolean operands in arithmetic and SUM, and
  `DIV_F64` for decimal averages.
- `scripts/export_native_raw.py` caches full dbgen tables as Parquet and
  exports query-referenced columns to headerless raw TSV manifests
  (`aigen-native-raw-v1`); no query filters, flags, ranks or derived keys
  enter raw TSV files.
- Ten declarative operator graphs (`Q1, Q3, Q4, Q6, Q10, Q11, Q12, Q15,
  Q18, Q19`) join the existing `Q2/Q20/Q21` plans with no query-name branch
  in code generation.

At SF1/SF2, all 26 receipts are exact against both the generic C reference
and DuckDB, quiet-verified and eligible; ratios span 0.476526-
0.731810 of DuckDB time (1.366x-2.099x faster).

### Exploration 1 (accepted): generic type and grouping extensions

- `include/aigen_rel.h`, `src/aigen_rel.c`: validate STR group keys as
  scanned string columns; compare key slices with `memcmp`, hash with
  `aigen_rel_hash_bytes`, copy slices into group output; add DEC4/DEC6
  width/compare/digest/sink paths, aggregate `result_type` overrides and
  `DIV_F64`; accept boolean expressions as i64 in arithmetic and SUM.
- `src/aigen_rel_codegen.c`, `src/aigen_rel_lane.c`: emit string-key hashes,
  comparisons and slice copies with input bases preloaded; export and
  register the host hash/memcmp symbols; add DEC4/DEC6 copy paths.
- `include/aigen_tsv_sink.h`, `src/aigen_tsv_sink.c`: add exact scaled
  DEC4/DEC6 formatting through the shared decimal sink helper.

### Exploration 2 (accepted): full dbgen raw exports

- `scripts/export_native_raw.py` loads `tpch` in DuckDB once per scale,
  caches full raw tables under `.tmp/native-full-raw/`, and exports each
  query's referenced columns at full table cardinality.
- Manifests bind schema `aigen-native-raw-v1`, table rows/bytes/SHA-256,
  columns and source mirror SHA-256; both engines read identical TSV bytes.

### Exploration 3 (accepted): ten declarative plans and exactness

- `src/aigen_rel_tpch.c` adds Q1/Q3/Q4/Q6/Q10/Q11/Q12/Q15/Q18/Q19 using
  only scan/filter/project/join/group/topn; string membership and OR branches
  reuse the generic `string_in` predicate builder.
- `scripts/compare_rel_tpch.py` adds standard SQL for all queries and
  canonicalizes Q1's three average fields to ten decimal places; integer
  and decimal fields remain byte-exact.

## Architecture / Flow

```text
+--------------------------------------+
| layer: M3 engine extensions          |
| string groups, DEC4/DEC6, DIV_F64    |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: full dbgen raw TSV mirrors    |
| BOTH engines read identical bytes    |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: declarative plan + LLVM JIT   |
| no query-name branch in codegen      |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: paired full-chain receipts    |
| 13 queries x SF1/SF2, 26 eligible    |
+--------------------------------------+
```

## Code and receipt targets

| Target                                                                                          | Change                                                        |
| ----------------------------------------------------------------------------------------------- | ------------------------------------------------------------- |
| `include/aigen_rel.h`, `src/aigen_rel.c`                                                        | String group keys, DEC4/DEC6, boolean arithmetic/SUM, DIV_F64 |
| `src/aigen_rel_codegen.c`, `src/aigen_rel_lane.c`                                               | String-key kernels, DEC4/DEC6 copy and host symbols           |
| `include/aigen_tsv_sink.h`, `src/aigen_tsv_sink.c`                                              | Exact DEC4/DEC6 sink formatting                               |
| `src/aigen_rel_tpch.c`, `include/aigen_rel_tpch.h`                                              | Ten M3 declarative query plans                                |
| `src/aigen_rel_bench.c`                                                                         | Query dispatch for all 13 full-chain queries                  |
| `scripts/export_native_raw.py`                                                                  | Full dbgen raw Parquet cache and raw TSV export               |
| `scripts/compare_rel_tpch.py`                                                                   | Standard SQL, table sets and Q1 float normalization           |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`, `tests/test_compare_rel_tpch.py`                 | Reference, kernel fixture and comparator guards               |
| `docs/receipts/native-fullchain-m3-2026-12-23/`                                                 | 26 paired receipts and 26 raw manifests                       |
| `docs/receipts/tpch-suite-native-m3-2026-12-23/`, `docs/receipts/parquet-native-m3-2026-12-23/` | Refreshed suite and Parquet receipts                          |

## Verification gates

- `make test` (local): all C suites pass including string-group, DEC4/DEC6,
  boolean-sum and DIV_F64 reference fixtures.
- Remote `build/test_rel_kernel`: fixture plans pass generic and native
  lanes against the reference oracle, including the M3 feature fixture.
- Remote `tests/test_compare_rel_tpch.py`: guard tests pass.
- Code-lint: all 14 changed C/header/Python files report `code-lint/v1` pass
  with zero findings.
- Changed-line coverage: 900/944 executable changed C lines (95.34%) via
  gcov over `test_rel`, `test_rel_kernel` and the 13-query SF1 bench smoke.
- Paired full-chain receipts: 11 alternating quiet-core rounds for 13
  queries at SF1/SF2; exact answers against DuckDB and C reference; all 26
  eligible; receipts under `docs/receipts/native-fullchain-m3-2026-12-23/`.
- Refreshed suite receipts at digest `2b95a257271b69f16ac3790a63e2348b2ec18553f948613ea8cf40bc95e51db4`: 46 scenarios, 22 distinct
  queries, 2 scales, 0 unresolved, 46 wins, worst 0.388112,
  geometric mean 0.029619 (33.76x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.234294/0.255118,
  write 0.283210/0.294416.
- Documentation and public tree: `make lint-docs`, `check-public-tree.py`,
  `git diff --check`.

## Results

| Query | Scale | ai-gen      | DuckDB      | Ratio    | Speedup | relMAD (ai / duck) | Answer rows | Exact |
| ----- | ----- | ----------: | ----------: | -------: | ------: | ------------------ | ----------: | ----- |
| Q1    | SF1   | 1072.029 ms | 2071.322 ms | 0.517558 | 1.932x  | 0.05143 / 0.02927  | 4           | true  |
| Q1    | SF2   | 2021.522 ms | 3962.630 ms | 0.510147 | 1.960x  | 0.00305 / 0.01755  | 4           | true  |
| Q2    | SF1   | 93.005 ms   | 169.461 ms  | 0.548829 | 1.822x  | 0.00814 / 0.01810  | 100         | true  |
| Q2    | SF2   | 160.050 ms  | 329.834 ms  | 0.485245 | 2.061x  | 0.00235 / 0.01677  | 100         | true  |
| Q3    | SF1   | 785.427 ms  | 1439.706 ms | 0.545547 | 1.833x  | 0.00218 / 0.00444  | 10          | true  |
| Q3    | SF2   | 1549.390 ms | 2851.567 ms | 0.543347 | 1.840x  | 0.00265 / 0.01786  | 10          | true  |
| Q4    | SF1   | 721.042 ms  | 1170.361 ms | 0.616085 | 1.623x  | 0.00387 / 0.00131  | 5           | true  |
| Q4    | SF2   | 1439.448 ms | 2340.034 ms | 0.615140 | 1.626x  | 0.00370 / 0.00596  | 5           | true  |
| Q6    | SF1   | 547.978 ms  | 1149.944 ms | 0.476526 | 2.099x  | 0.00287 / 0.00103  | 1           | true  |
| Q6    | SF2   | 1129.937 ms | 2367.056 ms | 0.477359 | 2.095x  | 0.02753 / 0.01516  | 1           | true  |
| Q10   | SF1   | 650.041 ms  | 1344.971 ms | 0.483312 | 2.069x  | 0.00092 / 0.00455  | 20          | true  |
| Q10   | SF2   | 1285.281 ms | 2684.088 ms | 0.478852 | 2.088x  | 0.00247 / 0.00556  | 20          | true  |
| Q11   | SF1   | 84.558 ms   | 151.585 ms  | 0.557825 | 1.793x  | 0.00342 / 0.03244  | 1048        | true  |
| Q11   | SF2   | 149.994 ms  | 308.195 ms  | 0.486685 | 2.055x  | 0.00358 / 0.01485  | 10          | true  |
| Q12   | SF1   | 922.025 ms  | 1873.302 ms | 0.492192 | 2.032x  | 0.00315 / 0.00737  | 2           | true  |
| Q12   | SF2   | 1820.687 ms | 3635.842 ms | 0.500761 | 1.997x  | 0.00406 / 0.01827  | 2           | true  |
| Q15   | SF1   | 556.433 ms  | 1139.705 ms | 0.488225 | 2.048x  | 0.00345 / 0.00882  | 1           | true  |
| Q15   | SF2   | 1160.484 ms | 2317.887 ms | 0.500664 | 1.997x  | 0.00119 / 0.00413  | 1           | true  |
| Q18   | SF1   | 782.002 ms  | 1344.914 ms | 0.581452 | 1.720x  | 0.00269 / 0.00276  | 57          | true  |
| Q18   | SF2   | 1574.021 ms | 2784.897 ms | 0.565199 | 1.769x  | 0.00545 / 0.01565  | 100         | true  |
| Q19   | SF1   | 829.985 ms  | 1703.470 ms | 0.487232 | 2.052x  | 0.00213 / 0.00508  | 1           | true  |
| Q19   | SF2   | 1593.738 ms | 3264.972 ms | 0.488132 | 2.049x  | 0.00153 / 0.01773  | 1           | true  |
| Q20   | SF1   | 644.358 ms  | 1227.706 ms | 0.524847 | 1.905x  | 0.00170 / 0.00433  | 186         | true  |
| Q20   | SF2   | 1304.914 ms | 2487.079 ms | 0.524677 | 1.906x  | 0.00272 / 0.00414  | 367         | true  |
| Q21   | SF1   | 1038.608 ms | 1456.370 ms | 0.713149 | 1.402x  | 0.00555 / 0.00349  | 100         | true  |
| Q21   | SF2   | 2210.424 ms | 3020.489 ms | 0.731810 | 1.366x  | 0.00100 / 0.00394  | 100         | true  |

Timed windows include plan finalization, JIT preparation
(7-35 ms), raw parse plus pipeline
(64-2175 ms) and sink write.

## Decision log

| Observation                                               | Decision                                                                         |
| --------------------------------------------------------- | -------------------------------------------------------------------------------- |
| Fixed-integer group keys and DEC2 blocked M3 query shapes | Add STR group keys, DEC4/DEC6 and SUM scale overrides                            |
| Several queries count/sum boolean predicates              | Lower booleans to exact 0/1 i64 in arithmetic and SUM                            |
| Q1 averages are ratios of exact decimal sums              | Add DIV_F64 and canonicalize only those three float fields to ten decimal places |
| Existing fair mirrors were query-specific                 | Export full dbgen raw tables once, then query-referenced raw TSV columns         |
| All 26 M3 receipts beat DuckDB with exact answers         | Keep generic plan-driven engine and raw-input protocol                           |

## Remaining Unknowns

- Remaining TPC-H queries `Q5, Q7, Q8, Q9, Q13, Q14, Q16, Q17, Q22` are
  M3 batch-2 work and are not claimed by these receipts.
- Q1 average fields use a ten-decimal comparison because double summation
  order differs in the last few ULPs; all integer/decimal columns are exact.
- Q1 averages depend on `DIV_F64` double division; SQL engines may round
  differently at higher precision, so this comparator contract is explicit.
- Group output tables still allocate up to input row capacity; dense or
  spilling group paths remain future work.
