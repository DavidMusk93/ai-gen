# Native full-chain engine (M0/M1/M2/M3)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

All 22 TPC-H queries at SF1/SF2 now run on this same-input path: 44
scenarios beat DuckDB end to end with exact answers and quiet-verified
paired receipts. M3 batch 2 completed the remaining nine queries.

## Protocol

- **Shared input:** both engines read the identical headerless raw TSV files
  in the same raw directory and verify the manifest SHA-256 and every table's
  bytes, row count and SHA-256 before timing.
- **Timed window:** `ai-gen` times plan finalization, JIT preparation,
  raw source open/parse, relational pipeline execution and sink close in one
  process. DuckDB times `COPY (WITH read_csv(...) <SQL>) TO out`, including
  SQL dispatch/planning/execution and TSV write.
- **Oracle and warmup:** both paths warm up first and each timed round is
  checked against a DuckDB in-memory oracle. `ai-gen` also compares the
  generated answer digest against its generic C reference runner before the
  timer starts for the timed visit and after every invocation.
- **Exactness:** every round compares emitted TSV rows against the oracle
  byte for byte (Q2 decimal fields normalized to two places; Q1 averages,
  Q8 `mkt_share`, Q14 `promo_revenue` and Q17 `avg_yearly` normalized to ten
  decimal places; all other strings, integers and decimals exact).
- **Rounds:** 11 alternating paired rounds on one pinned quiet core, with
  whole-host and core quiet checks before and after and a relMAD gate of 0.10
  or less.
- **Identity:** receipts bind the raw manifest SHA-256, table bytes/rows/SHA,
  `repo_digest`, `binary_sha256`, compiler, NUMA node, governor, affinity and
  the answer SHA-256.

### Raw input footprint

| Query | Scale | Raw TSV bytes | Rows       | Raw MiB |
| ----- | ----- | ------------: | ---------: | ------: |
| Q1    | SF1   | 238,196,864   | 6,001,215  | 227.2   |
| Q1    | SF2   | 476,213,169   | 11,997,996 | 454.2   |
| Q2    | SF1   | 25,153,082    | 1,010,030  | 24.0    |
| Q2    | SF2   | 51,757,203    | 2,020,030  | 49.4    |
| Q3    | SF1   | 239,206,652   | 7,651,215  | 228.1   |
| Q3    | SF2   | 483,372,429   | 15,297,996 | 461.0   |
| Q4    | SF1   | 221,246,960   | 7,501,215  | 211.0   |
| Q4    | SF2   | 446,253,151   | 14,997,996 | 425.6   |
| Q5    | SF1   | 198,500,602   | 7,661,245  | 189.3   |
| Q5    | SF2   | 408,663,596   | 15,318,026 | 389.7   |
| Q6    | SF1   | 184,185,929   | 6,001,215  | 175.7   |
| Q6    | SF2   | 368,231,205   | 11,997,996 | 351.2   |
| Q7    | SF1   | 248,013,868   | 7,661,240  | 236.5   |
| Q7    | SF2   | 507,641,453   | 15,318,021 | 484.1   |
| Q8    | SF1   | 242,784,851   | 7,861,245  | 231.5   |
| Q8    | SF2   | 500,643,929   | 15,718,026 | 477.5   |
| Q9    | SF1   | 284,005,380   | 8,511,240  | 270.8   |
| Q9    | SF2   | 583,172,375   | 17,018,021 | 556.2   |
| Q10   | SF1   | 202,454,013   | 7,651,240  | 193.1   |
| Q10   | SF2   | 409,906,501   | 15,298,021 | 390.9   |
| Q11   | SF1   | 18,567,739    | 810,025    | 17.7    |
| Q11   | SF2   | 38,478,944    | 1,620,025  | 36.7    |
| Q12   | SF1   | 318,978,574   | 7,501,215  | 304.2   |
| Q12   | SF2   | 641,651,798   | 14,997,996 | 611.9   |
| Q13   | SF1   | 96,321,780    | 1,650,000  | 91.9    |
| Q13   | SF2   | 194,607,256   | 3,300,000  | 185.6   |
| Q14   | SF1   | 193,542,128   | 6,201,215  | 184.6   |
| Q14   | SF2   | 390,383,126   | 12,397,996 | 372.3   |
| Q15   | SF1   | 179,258,341   | 6,011,215  | 171.0   |
| Q15   | SF2   | 365,058,237   | 12,017,996 | 348.1   |
| Q16   | SF1   | 17,724,233    | 1,010,000  | 16.9    |
| Q16   | SF2   | 36,900,768    | 2,020,000  | 35.2    |
| Q17   | SF1   | 131,645,763   | 6,201,215  | 125.5   |
| Q17   | SF2   | 266,634,891   | 12,397,996 | 254.3   |
| Q18   | SF1   | 220,941,174   | 7,651,215  | 210.7   |
| Q18   | SF2   | 446,861,811   | 15,297,996 | 426.2   |
| Q19   | SF1   | 271,941,414   | 6,201,215  | 259.3   |
| Q19   | SF2   | 547,154,376   | 12,397,996 | 521.8   |
| Q20   | SF1   | 190,501,358   | 7,011,240  | 181.7   |
| Q20   | SF2   | 392,327,481   | 14,018,021 | 374.2   |
| Q21   | SF1   | 223,254,034   | 7,511,240  | 212.9   |
| Q21   | SF2   | 456,917,811   | 15,018,021 | 435.8   |
| Q22   | SF1   | 30,412,323    | 1,650,000  | 29.0    |
| Q22   | SF2   | 62,044,289    | 3,300,000  | 59.2    |

Each mirror carries the query-referenced raw columns at full table
cardinality.

The 19 M3 queries export from full dbgen tables with
`aigen-native-raw-v1` manifests; Q2/Q20/Q21 reuse their existing identical
raw TSV mirrors. Slashes list SF1 / SF2.

## Architecture

M0 moves the raw source and streaming sink into the root engine. The source
maps the file read-only and parses only projected fields without per-row
allocation.

It stores strings as offset/length slices into the mapping and keeps exact
`i32`/`i64`/`f64`/`date`/`dec2`/`dec4`/`dec6` domains.

The sink writes 1 MiB buffered chunks with manual integer/decimal/date
formatting.

M1 adds a generic relational plan and LLVM-C code generator:

```text
graph: flat
[raw TSV scan: projection, exact types, slices]
                         |
[filter/project expressions: column, const, arithmetic, compare, AND/OR/NOT, prefix/suffix/LIKE, date year, substr]
                         |
[hash join: INNER/SEMI/ANTI/LEFT, composite keys, column map]
                         |
[group aggregate: SUM/COUNT/MIN/MAX, string or fixed keys, DEC2/DEC4/DEC6]
                         |
[top-N stable sort -> streaming TSV sink]
                         |
[jitkit lane: one LLVM module per plan -> verify -> target -> emit -> ledger]
```

`src/aigen_rel_codegen.c` has no query-name branch. Each node lowers to an
LLVM function over the shared `aigen_rel_io` ABI.

Filter kernels evaluate the expression pool and compact passing rows.

Join build/probe kernels hash composite keys into an open-addressed head
table with per-row chains; LEFT join emits unmatched left rows with right
columns materialized as zero/empty values.

Group kernels probe a linear-probing group table and update exact
accumulators.

M3 adds string group keys (full `memcmp` compare plus host byte hash),
`SUM` result-scale overrides, boolean arithmetic, `DIV_F64`, `LIKE` patterns,
date-year extraction, `SUBSTR` slices and constant group keys.

M2 adds a generic `PROJECT` node. M3 declares the remaining plans as
generic operator graphs in `src/aigen_rel_tpch.c`:

- Q1: scan/filter `lineitem`, group by `(returnflag, linestatus)` with
  SUM/COUNT aggregates, project exact DEC2/DEC4/DEC6 columns and three
  `DIV_F64` averages, top-N by keys.
- Q3: filter `customer` on `BUILDING`, `orders` on the date window and
  `lineitem` on the ship-date cutoff; join orders/lineitem/customer, group
  by order key/priority/date with DEC4 revenue, top-10 by revenue and date.
- Q4: orders date filter, lineitem predicate filter, semi join on order key,
  group COUNT by order priority and order by priority.
- Q5: Asia-region supplier/nation build, 1994 order/customer build, lineitem
  composite join on order and supplier keys and customer/supplier nation
  equality, group revenue by nation.
- Q6: single lineitem filter with discount/quantity/date predicates and one
  exact DEC4 SUM aggregate.
- Q7: filtered ship-date lineitem joined to orders/customer and two nation
  roles, France/Germany pair predicate, group by nation pair and ship year.
- Q8: America customer region and supplier nation joins, part type filter,
  group by order year with exact total and boolean-weighted Brazil volume,
  project `brazil_volume / total_volume`.
- Q9: green part filter, supplier/partsupp/lineitem/orders/nation joins, group
  by nation and order year with exact DEC4 profit atoms.
- Q10: quarter order/return-flag filters, customer/orders/lineitem/nation
  joins, group by customer key/name with DEC4 revenue, top-20 by revenue.
- Q11: Germany supplier filter, part/partsupp/supplier/nation joins, group
  value by part key, compare against a global value group and project.
- Q12: order date and lineitem ship-mode/date column predicates, join on
  order key, group SUM of high/low priority boolean indicators by ship mode.
- Q13: filtered orders grouped by customer key, LEFT join against all
  customers with unmatched zero counts, distribution group and top-N.
- Q14: September lineitem/part join, group exact total and PROMO-weighted
  DEC4 volumes, project 100 * promo_volume / total_volume.
- Q15: supplier revenue group over the ship-date window, join supplier names,
  top-1 revenue with supplier-key tie break.
- Q16: brand/type/size part filter, complained-supplier anti join, two-level
  group deduplicating `(brand, type, size, supplier)` then COUNT by brand,
  type and size.
- Q17: lineitem aggregate by part key, filtered part/group join, lineitem
  probe threshold `quantity * count * 5 < sum_qty`, final DEC2 sum divided
  by 700.
- Q18: customer/orders/lineitem joins, group SUM(quantity) by order key,
  post-group HAVING sum > 300, top-100 by total price, date and order key.
- Q19: part brand/container/size filters, lineitem quantity/ship-mode/
  instruction filters, OR branches via `string_in`, join and DEC4 revenue SUM.
- Q20: Canadian forest-part threshold membership via grouped lineitem
  quantities, semi join and supplier name/address projection.
- Q21: late-delivery and multi-supplier lineitem groups, orders status filter,
  Saudi supplier join and top-100 late counts.
- Q22: phone-prefix and positive-balance group average, 1993 order anti join,
  `SUBSTR` country codes, constant-key scalar join threshold and top-N.

`src/aigen_rel.c` is the generic row-at-a-time reference oracle over the
same plan and raw files.

`scripts/export_native_raw.py` builds the full dbgen Parquet cache and
exports query-referenced columns to headerless TSV.

`scripts/compare_rel_tpch.py` owns the paired DuckDB protocol and receipt
identity.

## Results

Ratio is `aigen / DuckDB`, so values below 1 mean `ai-gen` is faster.
`compile` is JIT/module preparation; `execute` is raw TSV open/parse plus
the relational pipeline; `sink` is the TSV writer. All three are inside the
timed window.

| Query | Scale | Raw MiB | ai-gen      | DuckDB      | aigen / DuckDB | Speedup | compile   | execute     | sink     | relMAD (ai / duck) | Evidence                                                                                                                                                   |
| ----- | ----- | ------: | ----------: | ----------: | -------------: | ------: | --------: | ----------: | -------: | ------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q1    | SF1   | 227.2   | 973.576 ms  | 1991.610 ms | 0.488839       | 2.046x  | 13.157 ms | 960.200 ms  | 0.122 ms | 0.00138 / 0.00125  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q1-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q1-sf1.json)   |
| Q1    | SF2   | 454.2   | 1956.369 ms | 3928.006 ms | 0.498057       | 2.008x  | 13.476 ms | 1942.720 ms | 0.128 ms | 0.00237 / 0.01388  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q1-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q1-sf2.json)   |
| Q2    | SF1   | 24.0    | 91.059 ms   | 166.925 ms  | 0.545512       | 1.833x  | 29.439 ms | 61.573 ms   | 0.133 ms | 0.00405 / 0.01028  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 157.702 ms  | 333.993 ms  | 0.472172       | 2.118x  | 29.363 ms | 128.166 ms  | 0.153 ms | 0.00140 / 0.00750  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q2-sf2.json)   |
| Q3    | SF1   | 228.1   | 745.858 ms  | 1441.559 ms | 0.517397       | 1.933x  | 19.799 ms | 725.846 ms  | 0.104 ms | 0.00061 / 0.00395  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q3-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q3-sf1.json)   |
| Q3    | SF2   | 461.0   | 1477.248 ms | 2842.727 ms | 0.519659       | 1.924x  | 19.772 ms | 1457.272 ms | 0.099 ms | 0.00104 / 0.01522  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q3-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q3-sf2.json)   |
| Q4    | SF1   | 211.0   | 681.856 ms  | 1166.989 ms | 0.584287       | 1.711x  | 13.001 ms | 668.781 ms  | 0.102 ms | 0.00214 / 0.00192  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q4-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q4-sf1.json)   |
| Q4    | SF2   | 425.6   | 1371.943 ms | 2331.270 ms | 0.588496       | 1.699x  | 13.121 ms | 1358.728 ms | 0.101 ms | 0.00077 / 0.01428  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q4-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q4-sf2.json)   |
| Q5    | SF1   | 189.3   | 675.487 ms  | 1312.531 ms | 0.514645       | 1.943x  | 26.707 ms | 648.553 ms  | 0.097 ms | 0.00056 / 0.00516  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q5-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q5-sf1.json)   |
| Q5    | SF2   | 389.7   | 1388.791 ms | 2689.648 ms | 0.516347       | 1.937x  | 26.795 ms | 1361.899 ms | 0.095 ms | 0.00062 / 0.02295  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q5-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q5-sf2.json)   |
| Q6    | SF1   | 175.7   | 523.199 ms  | 1148.172 ms | 0.455680       | 2.195x  | 7.385 ms  | 515.763 ms  | 0.099 ms | 0.00126 / 0.00242  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q6-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q6-sf1.json)   |
| Q6    | SF2   | 351.2   | 1038.803 ms | 2286.826 ms | 0.454255       | 2.201x  | 7.413 ms  | 1031.208 ms | 0.100 ms | 0.00105 / 0.00612  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q6-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q6-sf2.json)   |
| Q7    | SF1   | 236.5   | 922.256 ms  | 1526.291 ms | 0.604247       | 1.655x  | 31.795 ms | 890.392 ms  | 0.099 ms | 0.00169 / 0.00588  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q7-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q7-sf1.json)   |
| Q7    | SF2   | 484.1   | 1944.631 ms | 3081.885 ms | 0.630988       | 1.585x  | 31.337 ms | 1913.179 ms | 0.097 ms | 0.00168 / 0.01278  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q7-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q7-sf2.json)   |
| Q8    | SF1   | 231.5   | 821.513 ms  | 1575.117 ms | 0.521556       | 1.917x  | 38.039 ms | 783.308 ms  | 0.100 ms | 0.00128 / 0.00387  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q8-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q8-sf1.json)   |
| Q8    | SF2   | 477.5   | 1638.996 ms | 3155.487 ms | 0.519411       | 1.925x  | 37.987 ms | 1600.951 ms | 0.100 ms | 0.00045 / 0.01507  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q8-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q8-sf2.json)   |
| Q9    | SF1   | 270.8   | 1025.976 ms | 1972.157 ms | 0.520231       | 1.922x  | 27.171 ms | 998.679 ms  | 0.122 ms | 0.00083 / 0.00243  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q9-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q9-sf1.json)   |
| Q9    | SF2   | 556.2   | 2109.594 ms | 4018.204 ms | 0.525009       | 1.905x  | 27.745 ms | 2081.648 ms | 0.111 ms | 0.00069 / 0.01180  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q9-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q9-sf2.json)   |
| Q10   | SF1   | 193.1   | 637.242 ms  | 1339.212 ms | 0.475833       | 2.102x  | 20.180 ms | 617.099 ms  | 0.110 ms | 0.00064 / 0.00268  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q10-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q10-sf1.json) |
| Q10   | SF2   | 390.9   | 1260.392 ms | 2690.404 ms | 0.468477       | 2.135x  | 20.422 ms | 1239.893 ms | 0.104 ms | 0.00113 / 0.00542  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q10-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q10-sf2.json) |
| Q11   | SF1   | 17.7    | 83.421 ms   | 151.161 ms  | 0.551864       | 1.812x  | 20.260 ms | 63.036 ms   | 0.166 ms | 0.00123 / 0.02806  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q11-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q11-sf1.json) |
| Q11   | SF2   | 36.7    | 148.357 ms  | 306.801 ms  | 0.483563       | 2.068x  | 20.326 ms | 128.018 ms  | 0.093 ms | 0.00300 / 0.01649  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q11-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q11-sf2.json) |
| Q12   | SF1   | 304.2   | 866.844 ms  | 1871.343 ms | 0.463220       | 2.159x  | 18.116 ms | 848.612 ms  | 0.101 ms | 0.00141 / 0.00748  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q12-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q12-sf1.json) |
| Q12   | SF2   | 611.9   | 1728.033 ms | 3636.693 ms | 0.475166       | 2.105x  | 18.268 ms | 1709.646 ms | 0.103 ms | 0.00093 / 0.00937  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q12-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q12-sf2.json) |
| Q13   | SF1   | 91.9    | 331.100 ms  | 442.250 ms  | 0.748671       | 1.336x  | 12.770 ms | 318.252 ms  | 0.100 ms | 0.00113 / 0.00741  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q13-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q13-sf1.json) |
| Q13   | SF2   | 185.6   | 657.063 ms  | 923.731 ms  | 0.711314       | 1.406x  | 12.669 ms | 644.313 ms  | 0.097 ms | 0.00090 / 0.00442  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q13-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q13-sf2.json) |
| Q14   | SF1   | 184.6   | 576.535 ms  | 1190.061 ms | 0.484458       | 2.064x  | 12.473 ms | 563.970 ms  | 0.100 ms | 0.00266 / 0.00397  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q14-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q14-sf1.json) |
| Q14   | SF2   | 372.3   | 1101.248 ms | 2323.002 ms | 0.474062       | 2.109x  | 12.553 ms | 1088.585 ms | 0.103 ms | 0.00142 / 0.00344  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q14-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q14-sf2.json) |
| Q15   | SF1   | 171.0   | 521.270 ms  | 1126.895 ms | 0.462572       | 2.162x  | 14.718 ms | 506.551 ms  | 0.100 ms | 0.00124 / 0.00561  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q15-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q15-sf1.json) |
| Q15   | SF2   | 348.1   | 1105.987 ms | 2308.977 ms | 0.478994       | 2.088x  | 14.600 ms | 1091.267 ms | 0.096 ms | 0.00059 / 0.00630  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q15-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q15-sf2.json) |
| Q16   | SF1   | 16.9    | 110.911 ms  | 142.720 ms  | 0.777122       | 1.287x  | 24.133 ms | 84.827 ms   | 1.500 ms | 0.00300 / 0.02103  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q16-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q16-sf1.json) |
| Q16   | SF2   | 35.2    | 201.396 ms  | 285.537 ms  | 0.705324       | 1.418x  | 24.010 ms | 175.343 ms  | 2.061 ms | 0.00343 / 0.01942  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q16-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q16-sf2.json) |
| Q17   | SF1   | 125.5   | 623.006 ms  | 987.180 ms  | 0.631097       | 1.585x  | 19.648 ms | 603.271 ms  | 0.107 ms | 0.00395 / 0.00730  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q17-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q17-sf1.json) |
| Q17   | SF2   | 254.3   | 1291.786 ms | 1966.714 ms | 0.656824       | 1.522x  | 20.162 ms | 1271.525 ms | 0.103 ms | 0.00382 / 0.00324  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q17-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q17-sf2.json) |
| Q18   | SF1   | 210.7   | 760.206 ms  | 1335.220 ms | 0.569349       | 1.756x  | 13.982 ms | 746.128 ms  | 0.118 ms | 0.00400 / 0.00834  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q18-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q18-sf1.json) |
| Q18   | SF2   | 426.2   | 1527.269 ms | 2710.121 ms | 0.563543       | 1.774x  | 14.583 ms | 1512.513 ms | 0.140 ms | 0.00181 / 0.00928  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q18-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q18-sf2.json) |
| Q19   | SF1   | 259.3   | 815.840 ms  | 1700.090 ms | 0.479880       | 2.084x  | 32.940 ms | 782.762 ms  | 0.106 ms | 0.00033 / 0.00552  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q19-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q19-sf1.json) |
| Q19   | SF2   | 521.8   | 1562.594 ms | 3246.823 ms | 0.481269       | 2.078x  | 32.771 ms | 1529.825 ms | 0.106 ms | 0.00093 / 0.01535  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q19-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q19-sf2.json) |
| Q20   | SF1   | 181.7   | 619.110 ms  | 1219.220 ms | 0.507792       | 1.969x  | 31.337 ms | 587.650 ms  | 0.120 ms | 0.00065 / 0.00470  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 1249.727 ms | 2497.478 ms | 0.500396       | 1.998x  | 31.391 ms | 1218.186 ms | 0.136 ms | 0.00035 / 0.00788  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 988.147 ms  | 1461.586 ms | 0.676078       | 1.479x  | 34.560 ms | 953.481 ms  | 0.103 ms | 0.00417 / 0.00121  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.8   | 2100.878 ms | 3010.775 ms | 0.697786       | 1.433x  | 34.960 ms | 2065.875 ms | 0.107 ms | 0.00173 / 0.01174  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q21-sf2.json) |
| Q22   | SF1   | 29.0    | 118.219 ms  | 201.480 ms  | 0.586752       | 1.704x  | 24.743 ms | 93.373 ms   | 0.102 ms | 0.00272 / 0.00438  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q22-sf1.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q22-sf1.json) |
| Q22   | SF2   | 59.2    | 211.627 ms  | 394.330 ms  | 0.536674       | 1.863x  | 24.908 ms | 186.562 ms  | 0.105 ms | 0.00142 / 0.00930  | [receipt](receipts/native-fullchain-m3b2-2026-12-23/compare-rel-q22-sf2.json), [manifest](receipts/native-fullchain-m3b2-2026-12-23/manifest-q22-sf2.json) |

All 44 receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values. Ratios span
0.454255-0.777122 of DuckDB time (1.287x-2.201x faster).

### What the numbers include

The timed window includes 7-38 ms of JIT
preparation and 62-2082 ms of source parse plus
pipeline execution, plus sink write. Even with preparation charged to every
visit, all 44 scenarios remain faster than DuckDB on the same raw files.

Each answer is verified against both the generic C reference runner and
DuckDB every round; no encoded, filtered, closed or precomputed input is
read.

## Fairness boundaries

- Both engines run single-threaded on one quiet core of one Xeon Platinum
  8336C (NUMA node 1, `performance` governor); DuckDB uses 2.0.1 with
  `threads=1`, `preserve_insertion_order=false` and `memory_limit=32GB`.
- Mirrors hold the query-referenced raw columns, not all TPC-H table columns;
  both engines read the identical TSV bytes verified by SHA-256.
- `ai-gen` includes plan finalization and JIT preparation in the timer and
  excludes only process startup and the pre-timer reference oracle. DuckDB
  includes SQL text dispatch, planning and execution.
- All 22 TPC-H queries at SF1/SF2 are covered by native full-chain receipts;
  the legacy hand-written [raw TSV fair arm](fair-tpch.md) remains as a
  historical external baseline.
- The encoded 46-scenario suite still measures pre-closed inputs at
  0.000059-0.000244; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.454-0.777x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `9370dde0ee64c9c9de0deb44699058c7b06b2643f18ff709b29ff693a7d145a4` |
| Binary SHA-256    | `8dbf243b836730ee7cbd473ba134a886699066c7b1cc882202ade191944a8d72` |
| Compiler          | cc (Debian 12.2.0-14) 12.2.0, `-O2 -g -DNDEBUG`                    |
| Lane              | jitkit LLVM 14 C API, `opt_level=0`                                |
| DuckDB            | 2.0.1                                                              |

### Raw manifest SHA-256

| Query | SF1 manifest SHA-256                                               | SF2 manifest SHA-256                                               |
| ----- | ------------------------------------------------------------------ | ------------------------------------------------------------------ |
| Q1    | `c9b0878330156c7862885ee5291a9b89637fe527555fb2759e2f78fb15c237ec` | `5b841cb7851b5a15c163f4cb44e0c081d7fff6aeb174a5c3fc3bde02f3cddc75` |
| Q2    | `ec25255170841d75e7bcd1543be78d16689131f48476a0e1a909a6d1e5bc9962` | `b90a77e35eb5ca4733221daa86e8d78c3abde66f61796099b4e694e46cbb2291` |
| Q3    | `93d9b91e9dd1f28663d7866c45f9dcb9236be7074862b3e35f0c89f74cbebbef` | `c6166f580d0e77cff5f71a6f2ee84e4bf8034c2b750bf64b289907648b6bf0b5` |
| Q4    | `de6cca50aab509099162be0b88f40b61b771720c3e30457bfd3085ac82889a9d` | `79244330bf81e5ed6f07dec0b7e02507be314c6df5862fdb43fdf6b35e1ffa2a` |
| Q5    | `79dc5cd2d74f743c4b709c57f6ed5bd16dfbe3d6c5ded93cb8743409e1b106a4` | `c3c0c7d3e485c70382ae9d3ed7565375aa4f5c95576fe836a6e289bb075ccfc7` |
| Q6    | `e81ec7a573b3700ba0ad35223247ec1f4c78e076a3ca89faac92782f58501ddc` | `f39ee15e4f76808166034cb3b3b39bb742dfce2503b03e27175fa0240277f62f` |
| Q7    | `6693f27371aea8c3f704f811dbb234a5d08b53f8635da721415450f9d846bf79` | `2c22cdbc750bc0f548baab45d59ef0b76ff4385d8b0a7404d2f20da67f6e6535` |
| Q8    | `7b8aec1453af6fac771a4fdb8c640c800b1a86fa2854ee4cdf898e7ef35bbe01` | `66561a25176c28def9abe9298689879d2e949121638c50acfc0589906680748b` |
| Q9    | `86a0f2f8283a262357750fb7a14f5dc169e7459cb9cc0920d49d815919a72e2a` | `785e937f009fe9afb4339b73553340fa6fd10ba96db6ef13561a6dac22bb5fce` |
| Q10   | `b22bd266469c72d8196c95b1a878f32f73a3e2e2364dd1c0b16c6553671dabe6` | `407810b86c82b722e7ca166ec2cde6fe0a869e1d43d06ebdf804cf8f539e1085` |
| Q11   | `c496c5d2a5dccc1fb8ca4781a9cea389740b759597a79e9165c0e8d429aebe03` | `4ea011c86bf6caf8b01f6b061b41653c0779c4fb814e153dd7de3101725de4d0` |
| Q12   | `1347ab61567147c1f934b943b745b4cbb99cc9af9897e432d4b060b364203dd6` | `afbcd5bf33ef67497a323bcca59a16f807ab4c390178117b0580461559a307f4` |
| Q13   | `9f8444731279f8114069e2cadd3c0ef38b39f7ea1017d7dc4b12d985e53fe0ff` | `85261b922c631244498408f271e73492f5c084f2a7b1c6d11320116d91c9d41e` |
| Q14   | `9e410975866b7d28cbaece852c71c8978db889f801dc0ab25ef68196535f19c5` | `74e00cf21e761720c683f7e3fc798afca1cd20eaa0db32aa3fb9c33499e29712` |
| Q15   | `37d9f1699deeb5f14263f853ebeb9e4e99daddfaf84d04c9479b43bf37c4c3b1` | `e1c34dddaec03105653ac5bd3e7b7dfeafa8039fb3d00fecfd3cd32a527820e0` |
| Q16   | `727e6185331e4d3982b965ad315245d8154f8f807977efc5cdcc33b887bddc19` | `2e1d75b02099212831ca519d4f10b013e394d5d62faa9f849dc8d27b2ce77ee8` |
| Q17   | `c2fca6c039353cf4541e9e6d28c9111d4c64eb7d8087dc9e083e852f9a12d4bf` | `92db41f717b676bf778894f85bbb5acdcd6ab2070e53ce6058fb0eb4b5c38ac2` |
| Q18   | `546ce9ba8af1e291577c4f4ef81b532b3d00bfb24f9ba25bac730f73f6ee8d35` | `8e93e101d81b9ca2716c249716f712287465b09c563809f8c2efa96a866ed7a9` |
| Q19   | `ecad5a2bab95ebd478a153b1d0a827a8812ba8937f506c597e84bd296ccb87f3` | `f842c5288ae5e18b89d48f904b4a9dc0a29694ad6508170b4f2a437f3077537c` |
| Q20   | `d43bc5f4da391dbfdb655f9d0877ad5847819f3f46be2ea296872888d0c57609` | `c588d422de2c5fefe0e73de54f4bf2db7bc9aae37a3a33ac24c5a5857e991f85` |
| Q21   | `d60d2b68aa3f6f0fee0ad73fdd356f40ebf4faba63f9b6873493516592a69f19` | `8eeb941bf54a9d9d51a5d1ea666c98d3a4852257e9e8c66aa16a58d211c996d5` |
| Q22   | `108236b833e06884b63bd8d0200ea816b600a0fa0f70a70f499beb9749d961ad` | `0be68d622932d28a4562f9f48232dcc605dd2eb4ec44242e81e77f912c62d0d3` |

## Reproduce

```bash
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit \
  build/aigen_rel_bench build/test_rel_kernel
./build/test_rel_kernel

python3 scripts/export_native_raw.py --query q5 --scale 1 \
  --full-raw-dir .tmp/native-full-raw --raw-dir .tmp/native-raw-sf1/q5 \
  --manifest .tmp/native-raw-sf1/q5/manifest.json

python3 scripts/compare_rel_tpch.py --query q5 \
  --raw-dir .tmp/native-raw-sf1/q5 \
  --bench build/aigen_rel_bench \
  --rounds 11 --core 33 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final-m3b2/compare-rel-q5-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`).

A LLVM lane gate under `make test-lane` (`tests/test_rel_kernel.c`) runs
the TPC-H and M3/M3-batch-2 feature fixtures generically and natively
against the reference oracle.
