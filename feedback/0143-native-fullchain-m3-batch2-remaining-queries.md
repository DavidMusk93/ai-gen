---
id: "0143"
title: "Native full-chain M3 batch 2: generic LEFT/LIKE/year/substr and remaining nine TPC-H queries"
status: done
priority: P1
area: [fullchain, relational, jit, left-join, like, date-year, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Complete all 22 TPC-H query shapes on the native plan-driven raw-input full-chain engine with exact answers and faster end-to-end duels than DuckDB at SF1/SF2"
compat: "Adds LEFT join, LIKE patterns, DATE_YEAR, STR_SUBSTR and constant group keys to aigen_rel plus nine declarative plans and full dbgen exports. Source digest changes again and refreshes all 44 full-chain and suite/Parquet receipts."
---

# Native full-chain M3 batch 2: generic LEFT/LIKE/year/substr and remaining nine TPC-H queries

## Summary

M3 batch 2 completes the remaining nine TPC-H queries on the generic
plan-driven full-chain engine:

- `aigen_rel` adds `LEFT` join output mapping with zero/empty unmatched
  right cells, SQL `LIKE` patterns with `%`/`_`, `DATE_YEAR`, `SUBSTR`
  string slices (including derived string group keys), and constant group keys.
- Declarative plans cover `Q5, Q7, Q8, Q9, Q13, Q14, Q16, Q17, Q22` with no
  query-name branch in code generation; all 22 TPC-H queries now have
  full-chain SF1/SF2 receipts (44 total).
- Full dbgen raw exports add schemas for the nine new queries; Q2/Q20/Q21
  reuse their existing identical raw TSV mirrors.

All 44 receipts are exact against both the generic C reference and DuckDB,
quiet-verified and eligible; ratios span 0.454255-0.777122
of DuckDB time (1.287x-2.201x faster).

### Exploration 1 (accepted): generic batch-2 operators

- `include/aigen_rel.h`, `src/aigen_rel.c`, `src/aigen_rel_codegen.c`:
  add `AIGEN_REL_JOIN_LEFT`, `AIGEN_REL_EXPR_STR_LIKE`,
  `AIGEN_REL_EXPR_DATE_YEAR` and `AIGEN_REL_EXPR_STR_SUBSTR`; reference and
  LLVM kernels share host date-year and LIKE helpers; project/group output
  bases track derived substring slices.
- `src/aigen_rel_lane.c`: register date-year and LIKE host symbols, inherit
  string bases for derived keys and allocate LEFT join fanout capacity.
- `tests/test_rel.c`, `tests/test_rel_kernel.c`: add reference and native/generic
  fixtures for LIKE + date-year filtering, substring projection, LEFT join
  unmatched zero rows and constant-key grouping.

### Exploration 2 (accepted): nine declarative plans and join ordering

- Q5 reorders to build small Asia supplier/nation and 1994 orders/customer
  sides, then probes lineitem with composite order/supplier and nation keys;
  this removed the supplier-nation cross product and brought SF1/SF2 from
  ~1.21x slower to ~0.51x of DuckDB.
- Q13 groups filtered orders by customer first and LEFT joins all customers,
  avoiding the full order-customer row fanout.
- Q17 aggregates lineitem by part first, then probes lineitem against the
  filtered part/group side on the exact integer threshold
  `quantity * count * 5 < sum_qty`.
- Q16 deduplicates `(brand, type, size, supplier)` with a first group and
  counts supplier groups with a second group; Q22 uses `SUBSTR` country
  codes, a constant-key average group and an anti join for 1993 orders.

## Architecture / Flow

```text
+--------------------------------------+
| layer: batch-2 engine extensions     |
| LEFT join; LIKE; date year; substr   |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: 9 declarative plans           |
| no query-name branch in codegen      |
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
| layer: 44 paired full-chain receipts |
| all 22 queries x SF1/SF2 eligible    |
+--------------------------------------+
```

## Code and receipt targets

| Target                                                                                              | Change                                                   |
| --------------------------------------------------------------------------------------------------- | -------------------------------------------------------- |
| `include/aigen_rel.h`, `src/aigen_rel.c`                                                            | LEFT join, LIKE, DATE_YEAR, SUBSTR, constant groups      |
| `src/aigen_rel_codegen.c`, `src/aigen_rel_lane.c`                                                   | Host helpers, derived string bases, LEFT kernel and lane |
| `src/aigen_rel_tpch.c`, `include/aigen_rel_tpch.h`                                                  | Nine batch-2 declarative query plans                     |
| `src/aigen_rel_bench.c`                                                                             | Query dispatch for all 22 full-chain queries             |
| `scripts/export_native_raw.py`                                                                      | Raw TSV schemas for remaining nine queries               |
| `scripts/compare_rel_tpch.py`                                                                       | Standard SQL, table sets and float normalization         |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`, `tests/test_compare_rel_tpch.py`                     | Reference, kernel and comparator guards                  |
| `docs/receipts/native-fullchain-m3b2-2026-12-23/`                                                   | 44 full-chain receipts and 44 raw manifests              |
| `docs/receipts/tpch-suite-native-m3b2-2026-12-23/`, `docs/receipts/parquet-native-m3b2-2026-12-23/` | Refreshed suite and Parquet receipts                     |

## Verification gates

- `make test` (local): all C suites pass including batch-2 operator fixtures.
- Remote `build/test_rel_kernel`: generic and native lanes pass all TPC-H and
  M3/M3-batch-2 fixtures against the reference oracle.
- Remote comparator guard tests pass.
- Code-lint: all changed C/header/Python files report `code-lint/v1` pass
  with zero findings.
- Changed-line coverage: 1090/1158 executable changed C lines (94.13%)
  measured with gcov over `test_rel`, `test_rel_kernel` and the 22-query
  SF1 bench smoke.
- Paired full-chain receipts: 11 alternating quiet-core rounds for all 22
  queries at SF1/SF2; exact answers against DuckDB and C reference; all 44
  eligible; receipts under `docs/receipts/native-fullchain-m3b2-2026-12-23/`.
- Refreshed suite receipts at digest `9370dde0ee64c9c9de0deb44699058c7b06b2643f18ff709b29ff693a7d145a4`: 46 scenarios, 22 distinct
  queries, 2 scales, 0 unresolved, 46 wins, worst 0.406726,
  geometric mean 0.029527 (33.87x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.232442/0.255784,
  write 0.288389/0.287140.
- Documentation and public tree: `make lint-docs`, `check-public-tree.py`,
  `git diff --check`.

## Results (batch-2 queries)

| Query | Scale | ai-gen      | DuckDB      | Ratio    | Speedup | relMAD (ai / duck) | Answer rows | Exact |
| ----- | ----- | ----------: | ----------: | -------: | ------: | ------------------ | ----------: | ----- |
| Q5    | SF1   | 675.487 ms  | 1312.531 ms | 0.514645 | 1.943x  | 0.00056 / 0.00516  | 5           | true  |
| Q5    | SF2   | 1388.791 ms | 2689.648 ms | 0.516347 | 1.937x  | 0.00062 / 0.02295  | 5           | true  |
| Q7    | SF1   | 922.256 ms  | 1526.291 ms | 0.604247 | 1.655x  | 0.00169 / 0.00588  | 4           | true  |
| Q7    | SF2   | 1944.631 ms | 3081.885 ms | 0.630988 | 1.585x  | 0.00168 / 0.01278  | 4           | true  |
| Q8    | SF1   | 821.513 ms  | 1575.117 ms | 0.521556 | 1.917x  | 0.00128 / 0.00387  | 2           | true  |
| Q8    | SF2   | 1638.996 ms | 3155.487 ms | 0.519411 | 1.925x  | 0.00045 / 0.01507  | 2           | true  |
| Q9    | SF1   | 1025.976 ms | 1972.157 ms | 0.520231 | 1.922x  | 0.00083 / 0.00243  | 175         | true  |
| Q9    | SF2   | 2109.594 ms | 4018.204 ms | 0.525009 | 1.905x  | 0.00069 / 0.01180  | 175         | true  |
| Q13   | SF1   | 331.100 ms  | 442.250 ms  | 0.748671 | 1.336x  | 0.00113 / 0.00741  | 42          | true  |
| Q13   | SF2   | 657.063 ms  | 923.731 ms  | 0.711314 | 1.406x  | 0.00090 / 0.00442  | 41          | true  |
| Q14   | SF1   | 576.535 ms  | 1190.061 ms | 0.484458 | 2.064x  | 0.00266 / 0.00397  | 1           | true  |
| Q14   | SF2   | 1101.248 ms | 2323.002 ms | 0.474062 | 2.109x  | 0.00142 / 0.00344  | 1           | true  |
| Q16   | SF1   | 110.911 ms  | 142.720 ms  | 0.777122 | 1.287x  | 0.00300 / 0.02103  | 18314       | true  |
| Q16   | SF2   | 201.396 ms  | 285.537 ms  | 0.705324 | 1.418x  | 0.00343 / 0.01942  | 24623       | true  |
| Q17   | SF1   | 623.006 ms  | 987.180 ms  | 0.631097 | 1.585x  | 0.00395 / 0.00730  | 1           | true  |
| Q17   | SF2   | 1291.786 ms | 1966.714 ms | 0.656824 | 1.522x  | 0.00382 / 0.00324  | 1           | true  |
| Q22   | SF1   | 118.219 ms  | 201.480 ms  | 0.586752 | 1.704x  | 0.00272 / 0.00438  | 7           | true  |
| Q22   | SF2   | 211.627 ms  | 394.330 ms  | 0.536674 | 1.863x  | 0.00142 / 0.00930  | 7           | true  |

All 44 receipts (all 22 queries at SF1/SF2) are recorded in
`docs/native-fullchain.md`.

## Decision log

| Observation                                            | Decision                                                                                             |
| ------------------------------------------------------ | ---------------------------------------------------------------------------------------------------- |
| Q5 built supplier-nation cross product before lineitem | Reorder joins around small Asia supplier and 1994 order sides; ratio passes below 1                  |
| Q13 needs customer zero-order rows                     | Group filtered orders by customer, LEFT join all customers, zero unmatched counts                    |
| Q17 averages require per-part sum/count                | Reuse integer threshold `quantity * count * 5 < sum_qty`; probe lineitem against small filtered side |
| LIKE, DATE_YEAR and SUBSTR recur across queries        | Add generic expressions and host helpers instead of query-specific codegen                           |
| All 22 queries covered on same-input path              | Keep raw manifests and paired receipts as primary fair-duel evidence                                 |

## Remaining Unknowns

- Q1/Q8/Q14/Q17 floating fields compare at ten decimal places; exact decimal
  and integer fields remain byte-exact.
- Group output tables allocate capacity from input rows; bounded growth and
  spill paths remain future work.
- The encoded suite still measures pre-closed inputs and is not same-input
  engine speed; raw full-chain receipts are the fair claim.
