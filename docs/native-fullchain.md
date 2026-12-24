# Native full-chain engine (M0/M1/M2/M3, shared-buffer reader, sorted groups and optimization framework)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

All 22 TPC-H queries at SF1/SF2 now run on this same-input path: 44
scenarios beat DuckDB end to end with exact answers and quiet-verified
paired receipts.

The shared-buffer reader scans each raw file once and reuses its columns
through the pipeline; the sorted-group fast path avoids hash tables for
monotonic integer keys.

The policy module admits a bounded heap for small top-N limits while the
profile/rule loop ranks the next generic optimization. The ratio range moves
to 0.230-0.597x.

## Optimization loop

Per-node profile telemetry, runtime policy decisions and ranked generic
hypotheses follow
[fullchain-optimization-framework.md](fullchain-optimization-framework.md).
Profiles are opt-in and never enter the timed window.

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

### Shared-buffer reader and pipeline reuse

The raw source scans the mapped TSV bytes in one pass.

It sizes column arrays from a row-capacity bound (`bytes / field_count + 1`)
instead of counting newlines first, and finds tab/newline boundaries with
16-byte SSE2 mask chunks plus a scalar tail.

Field parsers consume exact byte ranges: fixed-width date digits,
four-digit numeric chunks and the common two-fraction-digit decimal form
avoid per-digit loops and signed division.

Bounds, signs, leading zeros, CRLF and malformed field counts stay strict.

Filter nodes no longer copy every column. A generated filter kernel emits
a `uint64_t` physical-row selection into one shared array.

Downstream project, join, group, top-N, digest and sink code reads the
upstream scan columns through that map. The raw scan buffer is therefore
shared across the whole pipeline instead of being duplicated by each filter.

Large scan columns, intermediate table columns, selection vectors and
join/group scratch arrays use anonymous `mmap` plus `MADV_HUGEPAGE`,
falling back to malloc/calloc for small arrays.

SF2 lineitem minor faults dropped from about 212k to about 76k in Q21 after
the shared-buffer change.

Constant `LIKE` patterns are compiled during code generation into an
immutable segment descriptor embedded as a private LLVM global.

The host matcher scans each literal segment with an SSE2 first-byte filter
and anchors prefix/suffix segments; patterns with `_` or more than eight
segments retain the exact backtracking fallback.

### Sorted-group and memory-layout fast path

Group kernels compare candidate keys against each group's stored output
key columns instead of re-evaluating key expressions on a representative
input row, removing the representative scratch array.

A bounded key-equality helper checks lengths first and uses word-wise
compares for short strings, with a length-one fast path in the string hash.

The host probes single integer group keys for non-decreasing order,
including through filter selections. Sorted inputs use a hash-free
sequential group kernel.

Equal keys update the last group, and a changed key starts a new group
without probing a slot table. Group hash buckets use the pure policy
multiplier.

Join build buckets shrink only when the build side dominates probe so
probe-heavy joins keep low chain lengths.

### Policy module, node profiles and bounded top-N

`src/aigen_rel_policy.c` centralizes pure runtime choices over normalized
facts: sorted group mode, group/join bucket counts and top-N heap
admission. No policy function branches on a query name.

`aigen_rel_lane_run_profile` records rows, buckets, mode, selection output
and node wall time when explicitly requested; the normal lane path never
calls a clock.

`AIGEN_REL_PROFILE_OUT` makes the bench emit the profile JSON after the timed
window, so profiles cannot perturb measurement.

When `limit <= 1024` and `rows >= 4 * limit`, top-N selects with a bounded
heap of `limit` indices instead of sorting every row.

Comparisons break ties by logical row index, preserving the exact output
order of the stable full sort while avoiding the full row index allocation.

The one-pass raw reader also adds a fast no-dot decimal path, two/three-
digit SWAR tails, and 400-year plus 1900-2100 month-day date tables.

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
[top-N stable sort or bounded heap -> streaming TSV sink]
                         |
[jitkit lane: one LLVM module per plan -> verify -> target -> emit -> ledger]
```

`src/aigen_rel_codegen.c` has no query-name branch. Each node lowers to an
LLVM function over the shared `aigen_rel_io` ABI.

Filter kernels evaluate the expression pool and write passing physical row
indices into a shared selection vector.

Join build/probe kernels hash composite keys into an open-addressed head
table with per-row chains and map selected build/probe rows to their physical
columns.

LEFT join emits unmatched left rows with right columns materialized as
zero/empty values.

Group kernels probe a linear-probing group table or take the sorted
sequential path, then update exact accumulators.

M3 adds string group keys, `SUM` result-scale overrides, boolean arithmetic,
`DIV_F64`, `LIKE` patterns, date-year extraction, `SUBSTR` slices and
constant group keys.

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

| Query | Scale | Raw MiB | ai-gen      | DuckDB      | aigen / DuckDB | Speedup | compile   | execute     | sink     | relMAD (ai / duck) | Evidence                                                                                                                                                             |
| ----- | ----- | ------: | ----------: | ----------: | -------------: | ------: | --------: | ----------: | -------: | ------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q1    | SF1   | 227.2   | 502.293 ms  | 2007.018 ms | 0.250269       | 3.996x  | 12.499 ms | 489.796 ms  | 0.121 ms | 0.00449 / 0.00420  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q1-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q1-sf1.json)   |
| Q1    | SF2   | 454.2   | 988.059 ms  | 3920.515 ms | 0.252023       | 3.968x  | 12.535 ms | 975.254 ms  | 0.125 ms | 0.00441 / 0.01470  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q1-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q1-sf2.json)   |
| Q2    | SF1   | 24.0    | 69.328 ms   | 178.075 ms  | 0.389321       | 2.569x  | 31.575 ms | 37.508 ms   | 0.145 ms | 0.00580 / 0.01316  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 101.492 ms  | 329.937 ms  | 0.307610       | 3.251x  | 29.815 ms | 71.569 ms   | 0.160 ms | 0.00233 / 0.01653  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q2-sf2.json)   |
| Q3    | SF1   | 228.1   | 414.203 ms  | 1441.570 ms | 0.287328       | 3.480x  | 19.536 ms | 394.697 ms  | 0.099 ms | 0.00400 / 0.01998  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q3-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q3-sf1.json)   |
| Q3    | SF2   | 461.0   | 804.501 ms  | 2811.309 ms | 0.286166       | 3.494x  | 19.336 ms | 785.043 ms  | 0.103 ms | 0.00099 / 0.01509  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q3-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q3-sf2.json)   |
| Q4    | SF1   | 211.0   | 364.684 ms  | 1168.936 ms | 0.311980       | 3.205x  | 12.770 ms | 351.883 ms  | 0.106 ms | 0.00248 / 0.00127  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q4-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q4-sf1.json)   |
| Q4    | SF2   | 425.6   | 727.900 ms  | 2330.737 ms | 0.312305       | 3.202x  | 12.772 ms | 714.958 ms  | 0.102 ms | 0.00198 / 0.01008  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q4-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q4-sf2.json)   |
| Q5    | SF1   | 189.3   | 416.622 ms  | 1328.053 ms | 0.313709       | 3.188x  | 26.404 ms | 390.121 ms  | 0.102 ms | 0.00361 / 0.00559  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q5-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q5-sf1.json)   |
| Q5    | SF2   | 389.7   | 867.489 ms  | 2676.499 ms | 0.324113       | 3.085x  | 26.426 ms | 841.098 ms  | 0.103 ms | 0.00220 / 0.00747  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q5-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q5-sf2.json)   |
| Q6    | SF1   | 175.7   | 278.704 ms  | 1150.163 ms | 0.242317       | 4.127x  | 7.178 ms  | 271.473 ms  | 0.103 ms | 0.00473 / 0.00089  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q6-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q6-sf1.json)   |
| Q6    | SF2   | 351.2   | 548.712 ms  | 2282.999 ms | 0.240347       | 4.161x  | 7.233 ms  | 541.408 ms  | 0.110 ms | 0.00413 / 0.00277  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q6-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q6-sf2.json)   |
| Q7    | SF1   | 236.5   | 558.002 ms  | 1524.341 ms | 0.366061       | 2.732x  | 30.321 ms | 527.568 ms  | 0.105 ms | 0.00260 / 0.00400  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q7-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q7-sf1.json)   |
| Q7    | SF2   | 484.1   | 1187.250 ms | 3050.275 ms | 0.389227       | 2.569x  | 30.342 ms | 1156.831 ms | 0.104 ms | 0.00359 / 0.01352  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q7-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q7-sf2.json)   |
| Q8    | SF1   | 231.5   | 511.235 ms  | 1578.650 ms | 0.323843       | 3.088x  | 37.726 ms | 473.418 ms  | 0.102 ms | 0.00114 / 0.00637  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q8-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q8-sf1.json)   |
| Q8    | SF2   | 477.5   | 1011.036 ms | 3181.452 ms | 0.317791       | 3.147x  | 38.080 ms | 972.530 ms  | 0.104 ms | 0.00214 / 0.01697  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q8-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q8-sf2.json)   |
| Q9    | SF1   | 270.8   | 643.917 ms  | 1991.364 ms | 0.323355       | 3.093x  | 27.186 ms | 616.545 ms  | 0.113 ms | 0.00195 / 0.00365  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q9-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q9-sf1.json)   |
| Q9    | SF2   | 556.2   | 1313.742 ms | 3989.533 ms | 0.329297       | 3.037x  | 27.007 ms | 1286.768 ms | 0.121 ms | 0.00237 / 0.00859  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q9-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q9-sf2.json)   |
| Q10   | SF1   | 193.1   | 368.501 ms  | 1357.384 ms | 0.271479       | 3.684x  | 21.016 ms | 347.285 ms  | 0.122 ms | 0.00428 / 0.01022  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q10-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q10-sf1.json) |
| Q10   | SF2   | 390.9   | 718.057 ms  | 2690.350 ms | 0.266901       | 3.747x  | 21.173 ms | 696.746 ms  | 0.118 ms | 0.00272 / 0.00377  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q10-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q10-sf2.json) |
| Q11   | SF1   | 17.7    | 59.232 ms   | 145.125 ms  | 0.408148       | 2.450x  | 20.943 ms | 38.194 ms   | 0.173 ms | 0.00657 / 0.00575  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q11-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q11-sf1.json) |
| Q11   | SF2   | 36.7    | 102.167 ms  | 308.396 ms  | 0.331286       | 3.019x  | 20.993 ms | 80.862 ms   | 0.106 ms | 0.00979 / 0.01306  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q11-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q11-sf2.json) |
| Q12   | SF1   | 304.2   | 430.024 ms  | 1872.099 ms | 0.229702       | 4.353x  | 17.610 ms | 412.344 ms  | 0.102 ms | 0.00359 / 0.00919  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q12-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q12-sf1.json) |
| Q12   | SF2   | 611.9   | 848.824 ms  | 3633.684 ms | 0.233599       | 4.281x  | 17.635 ms | 831.083 ms  | 0.107 ms | 0.00124 / 0.01083  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q12-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q12-sf2.json) |
| Q13   | SF1   | 91.9    | 167.409 ms  | 445.044 ms  | 0.376162       | 2.658x  | 13.808 ms | 153.553 ms  | 0.097 ms | 0.00287 / 0.00418  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q13-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q13-sf1.json) |
| Q13   | SF2   | 185.6   | 324.741 ms  | 927.981 ms  | 0.349944       | 2.858x  | 13.788 ms | 310.845 ms  | 0.101 ms | 0.00119 / 0.01011  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q13-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q13-sf2.json) |
| Q14   | SF1   | 184.6   | 319.359 ms  | 1189.101 ms | 0.268572       | 3.723x  | 12.294 ms | 306.978 ms  | 0.112 ms | 0.00050 / 0.00271  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q14-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q14-sf1.json) |
| Q14   | SF2   | 372.3   | 583.372 ms  | 2326.951 ms | 0.250702       | 3.989x  | 12.398 ms | 570.926 ms  | 0.108 ms | 0.00107 / 0.00635  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q14-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q14-sf2.json) |
| Q15   | SF1   | 171.0   | 284.464 ms  | 1120.865 ms | 0.253790       | 3.940x  | 15.130 ms | 269.228 ms  | 0.100 ms | 0.00155 / 0.00309  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q15-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q15-sf1.json) |
| Q15   | SF2   | 348.1   | 622.291 ms  | 2323.727 ms | 0.267799       | 3.734x  | 15.206 ms | 607.119 ms  | 0.106 ms | 0.00200 / 0.00573  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q15-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q15-sf2.json) |
| Q16   | SF1   | 16.9    | 84.779 ms   | 142.084 ms  | 0.596684       | 1.676x  | 23.657 ms | 59.511 ms   | 1.639 ms | 0.00445 / 0.01406  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q16-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q16-sf1.json) |
| Q16   | SF2   | 35.2    | 142.387 ms  | 281.923 ms  | 0.505058       | 1.980x  | 23.259 ms | 116.867 ms  | 2.233 ms | 0.00222 / 0.00781  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q16-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q16-sf2.json) |
| Q17   | SF1   | 125.5   | 406.607 ms  | 984.588 ms  | 0.412972       | 2.421x  | 19.946 ms | 386.562 ms  | 0.105 ms | 0.00421 / 0.01032  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q17-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q17-sf1.json) |
| Q17   | SF2   | 254.3   | 777.351 ms  | 1963.221 ms | 0.395957       | 2.526x  | 20.547 ms | 756.689 ms  | 0.103 ms | 0.00333 / 0.00574  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q17-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q17-sf2.json) |
| Q18   | SF1   | 210.7   | 381.382 ms  | 1339.477 ms | 0.284724       | 3.512x  | 14.560 ms | 366.751 ms  | 0.120 ms | 0.00358 / 0.00836  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q18-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q18-sf1.json) |
| Q18   | SF2   | 426.2   | 745.241 ms  | 2721.411 ms | 0.273843       | 3.652x  | 15.122 ms | 730.027 ms  | 0.134 ms | 0.00257 / 0.01188  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q18-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q18-sf2.json) |
| Q19   | SF1   | 259.3   | 490.926 ms  | 1693.880 ms | 0.289824       | 3.450x  | 31.304 ms | 459.445 ms  | 0.103 ms | 0.00134 / 0.00422  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q19-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q19-sf1.json) |
| Q19   | SF2   | 521.8   | 915.552 ms  | 3252.787 ms | 0.281467       | 3.553x  | 31.507 ms | 883.939 ms  | 0.110 ms | 0.00129 / 0.01384  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q19-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q19-sf2.json) |
| Q20   | SF1   | 181.7   | 366.243 ms  | 1222.964 ms | 0.299472       | 3.339x  | 31.128 ms | 334.939 ms  | 0.128 ms | 0.00157 / 0.00522  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 717.061 ms  | 2493.407 ms | 0.287583       | 3.477x  | 31.114 ms | 685.730 ms  | 0.142 ms | 0.00137 / 0.00424  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 504.869 ms  | 1460.482 ms | 0.345687       | 2.893x  | 36.039 ms | 468.511 ms  | 0.105 ms | 0.00263 / 0.00324  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.8   | 1056.071 ms | 3017.422 ms | 0.349991       | 2.857x  | 36.022 ms | 1019.927 ms | 0.103 ms | 0.00200 / 0.00921  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q21-sf2.json) |
| Q22   | SF1   | 29.0    | 76.024 ms   | 202.245 ms  | 0.375900       | 2.660x  | 24.772 ms | 51.362 ms   | 0.104 ms | 0.00693 / 0.00707  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q22-sf1.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q22-sf1.json) |
| Q22   | SF2   | 59.2    | 125.946 ms  | 393.069 ms  | 0.320416       | 3.121x  | 24.670 ms | 101.224 ms  | 0.098 ms | 0.00470 / 0.00597  | [receipt](receipts/native-fullchain-framework-2026-12-24/compare-rel-q22-sf2.json), [manifest](receipts/native-fullchain-framework-2026-12-24/manifest-q22-sf2.json) |

All 44 receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values. Ratios span
0.229702-0.596684 of DuckDB time (1.676x-4.353x faster).

Before the policy module, bounded top-N and optimization framework the
same receipts spanned 0.230038-0.593370 of DuckDB time;
all 44 receipts stayed exact and eligible.

### What the numbers include

The timed window includes 7-38 ms of JIT
preparation and 38-1287 ms of source parse plus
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
  0.000061-0.000261; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.230-0.597x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `8376cc467144a635cc6de6ff3f3495f1df37ca6a4335186f4f37d6e8b34317ba` |
| Binary SHA-256    | `ae4e018a77ce42f224a475182c1f9c5336437d34d5aed01f5676db38ca985989` |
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
  --out .tmp/rel-fullchain-final-framework/compare-rel-q5-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`).

A LLVM lane gate under `make test-lane` (`tests/test_rel_kernel.c`) runs
the TPC-H and M3/M3-batch-2 feature fixtures generically and natively
against the reference oracle.

The optimization loop has its own gate under `make test-opt-framework`
(`tests/test_fullchain_opt.py`) for profile collection, rule matching and
query-identity independence.
