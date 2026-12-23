# Native full-chain engine (M0/M1/M2/M3, raw parser fast path)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

All 22 TPC-H queries at SF1/SF2 now run on this same-input path: 44
scenarios beat DuckDB end to end with exact answers and quiet-verified
paired receipts.

The raw source fast path cut the dominant parse cost across every query,
moving the ratio range to 0.279-0.753x.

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

### Raw TSV parser fast path

The raw source parses each row in one forward pass: type-specific
digit/date parsers consume delimiters directly instead of calling
`memchr` per field and newline.

Numeric parsers accumulate unsigned magnitudes without per-digit division
and validate exact bounds and overflow after the digit run.

Newline counting uses a 64-byte SWAR loop that sums byte masks by multiply
shift instead of calling the libgcc popcount helper.

Large column arrays use anonymous `mmap` plus `MADV_HUGEPAGE`, reducing SF2
lineitem minor faults from ~87k to ~6k.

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
`SUM` result-scale overrides, boolean arithmetic, `DIV_F64`, `LIKE`
patterns, date-year extraction, `SUBSTR` slices and constant group keys.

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

| Query | Scale | Raw MiB | ai-gen      | DuckDB      | aigen / DuckDB | Speedup | compile   | execute     | sink     | relMAD (ai / duck) | Evidence                                                                                                                                                       |
| ----- | ----- | ------: | ----------: | ----------: | -------------: | ------: | --------: | ----------: | -------: | ------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q1    | SF1   | 227.2   | 677.308 ms  | 1992.642 ms | 0.339904       | 2.942x  | 13.134 ms | 664.053 ms  | 0.117 ms | 0.00296 / 0.00178  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q1-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q1-sf1.json)   |
| Q1    | SF2   | 454.2   | 1354.938 ms | 3913.121 ms | 0.346255       | 2.888x  | 13.278 ms | 1341.575 ms | 0.125 ms | 0.00382 / 0.01140  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q1-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q1-sf2.json)   |
| Q2    | SF1   | 24.0    | 74.130 ms   | 166.792 ms  | 0.444448       | 2.250x  | 29.145 ms | 44.842 ms   | 0.129 ms | 0.00328 / 0.01954  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 121.272 ms  | 330.232 ms  | 0.367234       | 2.723x  | 29.430 ms | 91.793 ms   | 0.162 ms | 0.00188 / 0.00543  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q2-sf2.json)   |
| Q3    | SF1   | 228.1   | 473.761 ms  | 1449.891 ms | 0.326756       | 3.060x  | 19.784 ms | 453.852 ms  | 0.099 ms | 0.00176 / 0.00403  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q3-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q3-sf1.json)   |
| Q3    | SF2   | 461.0   | 928.269 ms  | 2813.016 ms | 0.329991       | 3.030x  | 19.708 ms | 908.545 ms  | 0.100 ms | 0.00304 / 0.01280  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q3-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q3-sf2.json)   |
| Q4    | SF1   | 211.0   | 453.158 ms  | 1165.587 ms | 0.388781       | 2.572x  | 12.989 ms | 440.087 ms  | 0.098 ms | 0.00185 / 0.00276  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q4-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q4-sf1.json)   |
| Q4    | SF2   | 425.6   | 905.324 ms  | 2337.064 ms | 0.387377       | 2.581x  | 13.010 ms | 892.199 ms  | 0.103 ms | 0.00178 / 0.01596  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q4-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q4-sf2.json)   |
| Q5    | SF1   | 189.3   | 450.438 ms  | 1316.950 ms | 0.342031       | 2.924x  | 26.664 ms | 423.586 ms  | 0.095 ms | 0.00350 / 0.00196  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q5-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q5-sf1.json)   |
| Q5    | SF2   | 389.7   | 920.033 ms  | 2681.328 ms | 0.343126       | 2.914x  | 26.769 ms | 893.282 ms  | 0.101 ms | 0.00518 / 0.00992  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q5-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q5-sf2.json)   |
| Q6    | SF1   | 175.7   | 325.718 ms  | 1146.315 ms | 0.284144       | 3.519x  | 7.329 ms  | 318.323 ms  | 0.103 ms | 0.00280 / 0.00058  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q6-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q6-sf1.json)   |
| Q6    | SF2   | 351.2   | 637.465 ms  | 2279.052 ms | 0.279706       | 3.575x  | 7.374 ms  | 629.960 ms  | 0.111 ms | 0.00183 / 0.00232  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q6-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q6-sf2.json)   |
| Q7    | SF1   | 236.5   | 615.538 ms  | 1523.115 ms | 0.404131       | 2.474x  | 31.638 ms | 583.747 ms  | 0.099 ms | 0.00463 / 0.00647  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q7-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q7-sf1.json)   |
| Q7    | SF2   | 484.1   | 1329.587 ms | 3041.703 ms | 0.437119       | 2.288x  | 31.320 ms | 1297.801 ms | 0.098 ms | 0.00239 / 0.00646  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q7-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q7-sf2.json)   |
| Q8    | SF1   | 231.5   | 535.312 ms  | 1572.596 ms | 0.340400       | 2.938x  | 38.042 ms | 497.130 ms  | 0.098 ms | 0.00206 / 0.00331  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q8-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q8-sf1.json)   |
| Q8    | SF2   | 477.5   | 1072.375 ms | 3152.225 ms | 0.340196       | 2.939x  | 37.863 ms | 1034.432 ms | 0.104 ms | 0.00336 / 0.01865  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q8-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q8-sf2.json)   |
| Q9    | SF1   | 270.8   | 700.153 ms  | 1974.355 ms | 0.354624       | 2.820x  | 27.620 ms | 672.391 ms  | 0.113 ms | 0.00364 / 0.00160  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q9-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q9-sf1.json)   |
| Q9    | SF2   | 556.2   | 1439.816 ms | 3953.868 ms | 0.364154       | 2.746x  | 27.234 ms | 1412.521 ms | 0.115 ms | 0.00269 / 0.00849  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q9-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q9-sf2.json)   |
| Q10   | SF1   | 193.1   | 444.212 ms  | 1340.727 ms | 0.331321       | 3.018x  | 20.146 ms | 423.932 ms  | 0.104 ms | 0.00279 / 0.00535  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q10-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q10-sf1.json) |
| Q10   | SF2   | 390.9   | 864.054 ms  | 2687.086 ms | 0.321558       | 3.110x  | 20.371 ms | 843.559 ms  | 0.110 ms | 0.00221 / 0.00771  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q10-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q10-sf2.json) |
| Q11   | SF1   | 17.7    | 61.226 ms   | 150.359 ms  | 0.407196       | 2.456x  | 20.368 ms | 40.590 ms   | 0.168 ms | 0.00456 / 0.01272  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q11-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q11-sf1.json) |
| Q11   | SF2   | 36.7    | 102.459 ms  | 307.561 ms  | 0.333133       | 3.002x  | 20.206 ms | 82.004 ms   | 0.104 ms | 0.00719 / 0.00443  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q11-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q11-sf2.json) |
| Q12   | SF1   | 304.2   | 579.456 ms  | 1871.465 ms | 0.309627       | 3.230x  | 18.080 ms | 561.284 ms  | 0.100 ms | 0.00082 / 0.00727  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q12-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q12-sf1.json) |
| Q12   | SF2   | 611.9   | 1154.610 ms | 3655.606 ms | 0.315846       | 3.166x  | 18.104 ms | 1136.366 ms | 0.106 ms | 0.00151 / 0.02675  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q12-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q12-sf2.json) |
| Q13   | SF1   | 91.9    | 331.839 ms  | 440.504 ms  | 0.753317       | 1.327x  | 12.648 ms | 319.099 ms  | 0.094 ms | 0.00065 / 0.00596  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q13-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q13-sf1.json) |
| Q13   | SF2   | 185.6   | 662.549 ms  | 939.004 ms  | 0.705587       | 1.417x  | 12.786 ms | 649.630 ms  | 0.098 ms | 0.00159 / 0.01133  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q13-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q13-sf2.json) |
| Q14   | SF1   | 184.6   | 369.980 ms  | 1188.662 ms | 0.311257       | 3.213x  | 12.441 ms | 357.360 ms  | 0.103 ms | 0.00324 / 0.00347  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q14-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q14-sf1.json) |
| Q14   | SF2   | 372.3   | 695.664 ms  | 2341.747 ms | 0.297070       | 3.366x  | 12.629 ms | 682.938 ms  | 0.109 ms | 0.00317 / 0.01031  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q14-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q14-sf2.json) |
| Q15   | SF1   | 171.0   | 313.839 ms  | 1124.054 ms | 0.279203       | 3.582x  | 14.560 ms | 299.139 ms  | 0.102 ms | 0.00269 / 0.00370  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q15-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q15-sf1.json) |
| Q15   | SF2   | 348.1   | 677.530 ms  | 2316.533 ms | 0.292476       | 3.419x  | 14.527 ms | 662.958 ms  | 0.096 ms | 0.00264 / 0.00980  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q15-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q15-sf2.json) |
| Q16   | SF1   | 16.9    | 96.542 ms   | 141.741 ms  | 0.681114       | 1.468x  | 23.843 ms | 71.077 ms   | 1.462 ms | 0.00377 / 0.01109  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q16-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q16-sf1.json) |
| Q16   | SF2   | 35.2    | 171.206 ms  | 283.527 ms  | 0.603844       | 1.656x  | 23.875 ms | 145.299 ms  | 1.972 ms | 0.00166 / 0.01443  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q16-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q16-sf2.json) |
| Q17   | SF1   | 125.5   | 471.441 ms  | 984.055 ms  | 0.479080       | 2.087x  | 19.641 ms | 451.713 ms  | 0.105 ms | 0.00064 / 0.00825  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q17-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q17-sf1.json) |
| Q17   | SF2   | 254.3   | 974.029 ms  | 1966.085 ms | 0.495415       | 2.019x  | 20.277 ms | 953.611 ms  | 0.106 ms | 0.00702 / 0.00464  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q17-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q17-sf2.json) |
| Q18   | SF1   | 210.7   | 531.186 ms  | 1337.377 ms | 0.397185       | 2.518x  | 13.993 ms | 517.115 ms  | 0.115 ms | 0.00359 / 0.00529  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q18-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q18-sf1.json) |
| Q18   | SF2   | 426.2   | 1053.467 ms | 2723.312 ms | 0.386833       | 2.585x  | 14.564 ms | 1038.874 ms | 0.131 ms | 0.00360 / 0.01570  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q18-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q18-sf2.json) |
| Q19   | SF1   | 259.3   | 676.653 ms  | 1699.888 ms | 0.398057       | 2.512x  | 32.704 ms | 643.436 ms  | 0.109 ms | 0.00224 / 0.00132  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q19-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q19-sf1.json) |
| Q19   | SF2   | 521.8   | 1291.125 ms | 3288.471 ms | 0.392622       | 2.547x  | 32.660 ms | 1258.377 ms | 0.103 ms | 0.00527 / 0.01463  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q19-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q19-sf2.json) |
| Q20   | SF1   | 181.7   | 400.840 ms  | 1227.032 ms | 0.326675       | 3.061x  | 31.275 ms | 369.450 ms  | 0.124 ms | 0.00203 / 0.00437  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 797.357 ms  | 2485.187 ms | 0.320844       | 3.117x  | 31.330 ms | 765.961 ms  | 0.138 ms | 0.00141 / 0.00585  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 719.506 ms  | 1462.714 ms | 0.491898       | 2.033x  | 34.581 ms | 684.768 ms  | 0.106 ms | 0.00485 / 0.00235  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.8   | 1556.274 ms | 3021.763 ms | 0.515022       | 1.942x  | 34.635 ms | 1521.602 ms | 0.107 ms | 0.00337 / 0.00538  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q21-sf2.json) |
| Q22   | SF1   | 29.0    | 85.557 ms   | 203.708 ms  | 0.419997       | 2.381x  | 24.653 ms | 60.866 ms   | 0.099 ms | 0.00205 / 0.01238  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q22-sf1.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q22-sf1.json) |
| Q22   | SF2   | 59.2    | 144.332 ms  | 394.154 ms  | 0.366182       | 2.731x  | 24.753 ms | 119.533 ms  | 0.102 ms | 0.00177 / 0.00925  | [receipt](receipts/native-fullchain-rawopt-2026-12-23/compare-rel-q22-sf2.json), [manifest](receipts/native-fullchain-rawopt-2026-12-23/manifest-q22-sf2.json) |

All 44 receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values. Ratios span
0.279203-0.753317 of DuckDB time (1.327x-3.582x faster).

Before the raw parser fast path the same receipts spanned
0.454255-0.777122 of DuckDB time; the parser
changes improve every query without changing exactness or protocol.

### What the numbers include

The timed window includes 7-38 ms of JIT
preparation and 41-1522 ms of source parse plus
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
  0.000061-0.000247; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.279-0.753x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `ace8c9399d096fa2c115aa409a43a30144a682d3a4adc882cf6dcd4a4d30774d` |
| Binary SHA-256    | `117e93519c96eb57d3b1dfb43294fd6227c016b27c2836c6ce2e5252f5529b68` |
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
  --out .tmp/rel-fullchain-final-rawopt/compare-rel-q5-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`).

A LLVM lane gate under `make test-lane` (`tests/test_rel_kernel.c`) runs
the TPC-H and M3/M3-batch-2 feature fixtures generically and natively
against the reference oracle.
