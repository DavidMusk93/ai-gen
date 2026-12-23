# Native full-chain engine (M0/M1/M2/M3)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

On 13 TPC-H queries (`Q1, Q2, Q3, Q4, Q6, Q10, Q11, Q12, Q15, Q18,
Q19, Q20, Q21`) at SF1/SF2, all 26 scenarios beat DuckDB end to end
with exact answers and quiet-verified paired receipts.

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
  byte for byte (Q2 decimal fields normalized to two places; Q1 averages
  normalized to ten decimal places; all other strings, integers and decimals
  exact).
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
| Q6    | SF1   | 184,185,929   | 6,001,215  | 175.7   |
| Q6    | SF2   | 368,231,205   | 11,997,996 | 351.2   |
| Q10   | SF1   | 202,454,013   | 7,651,240  | 193.1   |
| Q10   | SF2   | 409,906,501   | 15,298,021 | 390.9   |
| Q11   | SF1   | 18,567,739    | 810,025    | 17.7    |
| Q11   | SF2   | 38,478,944    | 1,620,025  | 36.7    |
| Q12   | SF1   | 318,978,574   | 7,501,215  | 304.2   |
| Q12   | SF2   | 641,651,798   | 14,997,996 | 611.9   |
| Q15   | SF1   | 179,258,341   | 6,011,215  | 171.0   |
| Q15   | SF2   | 365,058,237   | 12,017,996 | 348.1   |
| Q18   | SF1   | 220,941,174   | 7,651,215  | 210.7   |
| Q18   | SF2   | 446,861,811   | 15,297,996 | 426.2   |
| Q19   | SF1   | 271,941,414   | 6,201,215  | 259.3   |
| Q19   | SF2   | 547,154,376   | 12,397,996 | 521.8   |
| Q20   | SF1   | 190,501,358   | 7,011,240  | 181.7   |
| Q20   | SF2   | 392,327,481   | 14,018,021 | 374.2   |
| Q21   | SF1   | 223,254,034   | 7,511,240  | 212.9   |
| Q21   | SF2   | 456,917,811   | 15,018,021 | 435.8   |

Each mirror carries the query-referenced raw columns at full table
cardinality.

The ten M3 queries export from full dbgen tables with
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
[filter/project expressions: column, const, arithmetic, compare, AND/OR/NOT, prefix/suffix]
                         |
[hash join: INNER/SEMI/ANTI, composite keys, column map]
                         |
[group aggregate: SUM/COUNT/MIN/MAX, string or fixed keys, DEC2/DEC4/DEC6]
                         |
[top-N stable sort -> streaming TSV sink]
                         |
[jitkit lane: one LLVM module per plan -> verify -> target -> emit -> ledger]
```

`src/aigen_rel_codegen.c` has no query-name branch. Each node lowers to an
LLVM function over the shared `aigen_rel_io` ABI.

Filter kernels evaluate the expression pool and compact passing rows. Join
build/probe kernels hash composite keys into an open-addressed head table
with per-row chains.

Group kernels probe a linear-probing group table and update exact
accumulators; M3 adds string group keys (full `memcmp` compare plus host
byte hash), `SUM` result-scale overrides, boolean arithmetic, and `DIV_F64`
for decimal averages.

M2 adds a generic `PROJECT` node. M3 declares ten more plans as generic
operator graphs in `src/aigen_rel_tpch.c`:

- Q1: scan/filter `lineitem`, group by `(returnflag, linestatus)` with
  SUM/COUNT aggregates, project exact DEC2/DEC4/DEC6 columns and three
  `DIV_F64` averages, top-N by keys.
- Q3: filter `customer` on `BUILDING`, `orders` on the date window and
  `lineitem` on the ship-date cutoff; join orders/lineitem/customer, group
  by order key/priority/date with DEC4 revenue, top-10 by revenue and date.
- Q4: orders date filter, lineitem predicate filter, semi join on order key,
  group COUNT by order priority and order by priority.
- Q6: single lineitem filter with discount/quantity/date predicates and one
  exact DEC4 SUM aggregate.
- Q10: quarter order/return-flag filters, customer/orders/lineitem/nation
  joins, group by customer key/name with DEC4 revenue, top-20 by revenue.
- Q11: Germany supplier filter, part/partsupp/supplier/nation joins, group
  value by part key, compare against a global value group and project.
- Q12: order date and lineitem ship-mode/date column predicates, join on
  order key, group SUM of high/low priority boolean indicators by ship mode.
- Q15: supplier revenue group over the ship-date window, join supplier names,
  top-1 revenue with supplier-key tie break.
- Q18: customer/orders/lineitem joins, group SUM(quantity) by order key,
  post-group HAVING sum > 300, top-100 by total price, date and order key.
- Q19: part brand/container/size filters, lineitem quantity/ship-mode/
  instruction filters, OR branches via `string_in`, join and DEC4 revenue SUM.

Existing Q2/Q20/Q21 plans keep their grouped/anti/semi-join closures:
European BRASS argmin, Canadian forest threshold membership, and Saudi
late-delivery supplier counts.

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

| Query | Scale | Raw MiB | ai-gen      | DuckDB      | aigen / DuckDB | Speedup | compile   | execute     | sink     | relMAD (ai / duck) | Evidence                                                                                                                                               |
| ----- | ----- | ------: | ----------: | ----------: | -------------: | ------: | --------: | ----------: | -------: | ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Q1    | SF1   | 227.2   | 1072.029 ms | 2071.322 ms | 0.517558       | 1.932x  | 14.255 ms | 1057.595 ms | 0.117 ms | 0.05143 / 0.02927  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q1-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q1-sf1.json)   |
| Q1    | SF2   | 454.2   | 2021.522 ms | 3962.630 ms | 0.510147       | 1.960x  | 13.260 ms | 2008.110 ms | 0.127 ms | 0.00305 / 0.01755  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q1-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q1-sf2.json)   |
| Q2    | SF1   | 24.0    | 93.005 ms   | 169.461 ms  | 0.548829       | 1.822x  | 29.069 ms | 63.627 ms   | 0.146 ms | 0.00814 / 0.01810  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 160.050 ms  | 329.834 ms  | 0.485245       | 2.061x  | 29.424 ms | 130.603 ms  | 0.157 ms | 0.00235 / 0.01677  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q2-sf2.json)   |
| Q3    | SF1   | 228.1   | 785.427 ms  | 1439.706 ms | 0.545547       | 1.833x  | 19.824 ms | 765.581 ms  | 0.097 ms | 0.00218 / 0.00444  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q3-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q3-sf1.json)   |
| Q3    | SF2   | 461.0   | 1549.390 ms | 2851.567 ms | 0.543347       | 1.840x  | 19.877 ms | 1529.348 ms | 0.102 ms | 0.00265 / 0.01786  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q3-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q3-sf2.json)   |
| Q4    | SF1   | 211.0   | 721.042 ms  | 1170.361 ms | 0.616085       | 1.623x  | 13.034 ms | 707.738 ms  | 0.097 ms | 0.00387 / 0.00131  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q4-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q4-sf1.json)   |
| Q4    | SF2   | 425.6   | 1439.448 ms | 2340.034 ms | 0.615140       | 1.626x  | 13.116 ms | 1426.161 ms | 0.099 ms | 0.00370 / 0.00596  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q4-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q4-sf2.json)   |
| Q6    | SF1   | 175.7   | 547.978 ms  | 1149.944 ms | 0.476526       | 2.099x  | 7.387 ms  | 540.508 ms  | 0.103 ms | 0.00287 / 0.00103  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q6-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q6-sf1.json)   |
| Q6    | SF2   | 351.2   | 1129.937 ms | 2367.056 ms | 0.477359       | 2.095x  | 7.438 ms  | 1122.398 ms | 0.107 ms | 0.02753 / 0.01516  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q6-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q6-sf2.json)   |
| Q10   | SF1   | 193.1   | 650.041 ms  | 1344.971 ms | 0.483312       | 2.069x  | 20.223 ms | 629.687 ms  | 0.111 ms | 0.00092 / 0.00455  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q10-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q10-sf1.json) |
| Q10   | SF2   | 390.9   | 1285.281 ms | 2684.088 ms | 0.478852       | 2.088x  | 20.388 ms | 1264.843 ms | 0.107 ms | 0.00247 / 0.00556  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q10-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q10-sf2.json) |
| Q11   | SF1   | 17.7    | 84.558 ms   | 151.585 ms  | 0.557825       | 1.793x  | 20.315 ms | 64.080 ms   | 0.176 ms | 0.00342 / 0.03244  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q11-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q11-sf1.json) |
| Q11   | SF2   | 36.7    | 149.994 ms  | 308.195 ms  | 0.486685       | 2.055x  | 20.332 ms | 129.353 ms  | 0.101 ms | 0.00358 / 0.01485  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q11-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q11-sf2.json) |
| Q12   | SF1   | 304.2   | 922.025 ms  | 1873.302 ms | 0.492192       | 2.032x  | 18.109 ms | 903.834 ms  | 0.097 ms | 0.00315 / 0.00737  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q12-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q12-sf1.json) |
| Q12   | SF2   | 611.9   | 1820.687 ms | 3635.842 ms | 0.500761       | 1.997x  | 18.230 ms | 1802.304 ms | 0.103 ms | 0.00406 / 0.01827  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q12-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q12-sf2.json) |
| Q15   | SF1   | 171.0   | 556.433 ms  | 1139.705 ms | 0.488225       | 2.048x  | 14.608 ms | 541.797 ms  | 0.098 ms | 0.00345 / 0.00882  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q15-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q15-sf1.json) |
| Q15   | SF2   | 348.1   | 1160.484 ms | 2317.887 ms | 0.500664       | 1.997x  | 14.616 ms | 1145.749 ms | 0.100 ms | 0.00119 / 0.00413  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q15-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q15-sf2.json) |
| Q18   | SF1   | 210.7   | 782.002 ms  | 1344.914 ms | 0.581452       | 1.720x  | 14.006 ms | 767.872 ms  | 0.115 ms | 0.00269 / 0.00276  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q18-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q18-sf1.json) |
| Q18   | SF2   | 426.2   | 1574.021 ms | 2784.897 ms | 0.565199       | 1.769x  | 14.617 ms | 1559.189 ms | 0.142 ms | 0.00545 / 0.01565  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q18-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q18-sf2.json) |
| Q19   | SF1   | 259.3   | 829.985 ms  | 1703.470 ms | 0.487232       | 2.052x  | 33.097 ms | 796.781 ms  | 0.114 ms | 0.00213 / 0.00508  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q19-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q19-sf1.json) |
| Q19   | SF2   | 521.8   | 1593.738 ms | 3264.972 ms | 0.488132       | 2.049x  | 32.815 ms | 1560.781 ms | 0.106 ms | 0.00153 / 0.01773  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q19-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q19-sf2.json) |
| Q20   | SF1   | 181.7   | 644.358 ms  | 1227.706 ms | 0.524847       | 1.905x  | 31.363 ms | 612.951 ms  | 0.127 ms | 0.00170 / 0.00433  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 1304.914 ms | 2487.079 ms | 0.524677       | 1.906x  | 31.416 ms | 1273.428 ms | 0.140 ms | 0.00272 / 0.00414  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 1038.608 ms | 1456.370 ms | 0.713149       | 1.402x  | 34.332 ms | 1004.234 ms | 0.104 ms | 0.00555 / 0.00349  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.8   | 2210.424 ms | 3020.489 ms | 0.731810       | 1.366x  | 34.564 ms | 2175.423 ms | 0.110 ms | 0.00100 / 0.00394  | [receipt](receipts/native-fullchain-m3-2026-12-23/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-m3-2026-12-23/manifest-q21-sf2.json) |

All 26 receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values. Ratios span
0.476526-0.731810 of DuckDB time (1.366x-
2.099x faster).

### What the numbers include

The timed window includes 7-35 ms of JIT
preparation and 64-2175 ms of source parse plus
pipeline execution, plus sink write. Even with preparation charged to every
visit, all 26 scenarios remain faster than DuckDB on the same raw files.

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
- Q1/Q2/Q3/Q4/Q6/Q10/Q11/Q12/Q15/Q18/Q19/Q20/Q21 at SF1/SF2 are covered by
  native full-chain receipts; the remaining nine TPC-H shapes (`Q5, Q7, Q8,
  Q9, Q13, Q14, Q16, Q17, Q22`) are open M3 batch-2 work and are not claimed.
  The legacy hand-written [raw TSV fair arm](fair-tpch.md) remains as a
  historical external baseline.
- The encoded 46-scenario suite still measures pre-closed inputs at
  0.000059-0.000237; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.477-0.732x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `2b95a257271b69f16ac3790a63e2348b2ec18553f948613ea8cf40bc95e51db4` |
| Binary SHA-256    | `f879ac71f0195971351bbc36332fc0306c21eaa9d9e5d2962122710f83ca6a7a` |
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
| Q6    | `e81ec7a573b3700ba0ad35223247ec1f4c78e076a3ca89faac92782f58501ddc` | `f39ee15e4f76808166034cb3b3b39bb742dfce2503b03e27175fa0240277f62f` |
| Q10   | `b22bd266469c72d8196c95b1a878f32f73a3e2e2364dd1c0b16c6553671dabe6` | `407810b86c82b722e7ca166ec2cde6fe0a869e1d43d06ebdf804cf8f539e1085` |
| Q11   | `c496c5d2a5dccc1fb8ca4781a9cea389740b759597a79e9165c0e8d429aebe03` | `4ea011c86bf6caf8b01f6b061b41653c0779c4fb814e153dd7de3101725de4d0` |
| Q12   | `1347ab61567147c1f934b943b745b4cbb99cc9af9897e432d4b060b364203dd6` | `afbcd5bf33ef67497a323bcca59a16f807ab4c390178117b0580461559a307f4` |
| Q15   | `37d9f1699deeb5f14263f853ebeb9e4e99daddfaf84d04c9479b43bf37c4c3b1` | `e1c34dddaec03105653ac5bd3e7b7dfeafa8039fb3d00fecfd3cd32a527820e0` |
| Q18   | `546ce9ba8af1e291577c4f4ef81b532b3d00bfb24f9ba25bac730f73f6ee8d35` | `8e93e101d81b9ca2716c249716f712287465b09c563809f8c2efa96a866ed7a9` |
| Q19   | `ecad5a2bab95ebd478a153b1d0a827a8812ba8937f506c597e84bd296ccb87f3` | `f842c5288ae5e18b89d48f904b4a9dc0a29694ad6508170b4f2a437f3077537c` |
| Q20   | `d43bc5f4da391dbfdb655f9d0877ad5847819f3f46be2ea296872888d0c57609` | `c588d422de2c5fefe0e73de54f4bf2db7bc9aae37a3a33ac24c5a5857e991f85` |
| Q21   | `d60d2b68aa3f6f0fee0ad73fdd356f40ebf4faba63f9b6873493516592a69f19` | `8eeb941bf54a9d9d51a5d1ea666c98d3a4852257e9e8c66aa16a58d211c996d5` |

## Reproduce

```bash
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit \
  build/aigen_rel_bench build/test_rel_kernel
./build/test_rel_kernel

python3 scripts/export_native_raw.py --query q1 --scale 1 \
  --full-raw-dir .tmp/native-full-raw --raw-dir .tmp/native-raw-sf1/q1 \
  --manifest .tmp/native-raw-sf1/q1/manifest.json

python3 scripts/compare_rel_tpch.py --query q1 \
  --raw-dir .tmp/native-raw-sf1/q1 \
  --bench build/aigen_rel_bench \
  --rounds 11 --core 33 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final-m3/compare-rel-q1-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`).

A LLVM lane gate under `make test-lane` (`tests/test_rel_kernel.c`) runs
Q2/Q20/Q21 and M3 feature fixtures generically and natively against the
reference oracle.
