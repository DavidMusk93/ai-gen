# Native full-chain engine (M0/M1/M2/M3, shared buffers, sorted/dense/host groups, single-key host group kernels, fan-out, liveness, swapped join probes, lazy payloads, host join builds, host scalar filters, host projects, short-digit SWAR scans and ranked radix top-N)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

All 22 TPC-H queries at SF1/SF2 now run on this same-input path: 44
scenarios beat DuckDB end to end with exact answers and quiet-verified
paired receipts.

The shared-buffer reader scans each raw file once and reuses its
columns; the sorted-group fast path avoids hash tables for monotonic
integer keys;

and the policy module admits bounded top-N heaps, tiled scan/filter
fusion, tiled scan-to-operator streaming, swapped semi/anti join probes
and lazy payload materialization.

It also admits raw-domain predicate pushdown, sampled host join probes and
string search routing.

It also admits dense-domain direct groups, typed host column-key group
kernels, host join builds for single fixed-width column keys and
raw-predicate eligibility facts.

Host scalar filters cover single-column numeric/string comparisons plus
LIKE; string, compare and range loops compact selections branchlessly, and
same-column range pairs plus single-leaf int32 comparisons use host SSE2 masks.

Host project loops cover columns, constants, substrings and numeric
expressions; cached full top-N ranks string keys for stable radix sorting.

SSE2 validation converts integers and DEC2 fields; ordered field branches,
one `safe_end` guard and 4..8 byte mask tables keep decimal dots on the fast
path, while `mem2reg` promotes generated kernel loops to SSA.

Scan hot state stays local with scalar fallbacks. Non-filtered raw tile
parsing runs unrolled hot loops with aligned entries, and dense direct
groups use interleaved cells.

Join buckets follow probe bias, and host SSE2 filters combine numeric masks
with string leaves.

Small-key groups inline one-byte keys, and sparse host join probes test a
compact 64-bit word bitmap before bucket loads; semi and anti joins share
filtered host probes including swapped streaming probes.

Low-selectivity lazy scans record row start offsets instead of per-row slices
and decode selected deferred fields from mapped TSV text in one pass; higher
selectivity lazy scans keep the slice path.

Single numeric-key groups route to typed host dense-direct, sorted and hash
kernels covering column COUNT/SUM/MIN/MAX aggregates, skipping generated
group functions for admitted shapes.

Sparse-match single fixed-width inner, semi and anti joins sample up to 256
probe rows and, when at most one third match, run a host hash-probe kernel
with width-grouped output copies; high-match joins keep generated JIT probes.

Sparse probes with at least 128 build rows, at least 262144 probe rows and
build rows at most one eighth of probe rows first test a compact word bitmap
with two mixed-hash bits per build key, avoiding unmatched bucket loads.

The profile/rule loop ranks the next generic optimization, records every
candidate disposition, and moves the ratio range to 0.100-0.368x.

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

It sizes column arrays from a row-capacity bound (`bytes /
field_count + 1`) instead of counting newlines first, and finds
tab/newline boundaries with 16-byte SSE2 mask chunks plus a scalar
tail.

Field parsers consume exact byte ranges: fixed-width date digits,
four-digit numeric chunks and the common two-fraction-digit decimal
form avoid per-digit loops and signed division;

bounds, signs, leading zeros, CRLF and malformed field counts stay
strict.

Filter nodes no longer copy every column. A generated filter kernel
emits a `uint64_t` physical-row selection into one shared array;

downstream project, join, group, top-N, digest and sink code reads
the upstream scan columns through that map. The raw scan buffer is
therefore shared across the whole pipeline instead of being
duplicated by each filter.

Large scan columns, intermediate table columns, selection vectors
and join/group scratch arrays use anonymous `mmap` plus
`MADV_HUGEPAGE`, falling back to malloc/calloc for small arrays.

SF2 lineitem minor faults dropped from about 212k to about 76k in
Q21 after the shared-buffer change.

Constant `LIKE` patterns are compiled during code generation into an
immutable segment descriptor embedded as a private LLVM global.

The host matcher scans each literal segment with an SSE2 first-byte
filter and anchors prefix/suffix segments; patterns with `_` or more
than eight segments retain the exact backtracking fallback.

### Sorted-group and memory-layout fast path

Group kernels compare candidate keys against each group's stored
output key columns instead of re-evaluating key expressions on a
representative input row, removing the representative scratch array.

A bounded key-equality helper checks lengths first and uses word-
wise compares for short strings, with a length-one fast path in the
string hash.

The host probes single integer group keys for non-decreasing order,
including through filter selections.

Sorted inputs use a hash-free sequential group kernel: equal keys
update the last group, and a changed key starts a new group without
probing a slot table.

Group hash buckets use the pure policy multiplier, and join build
buckets shrink only when the build side dominates probe so probe-
heavy joins keep low chain lengths.

For single integer or date group keys with a dense bounded domain
(rows `>= 1024`, non-zero span `<= rows` and `<= 4M`), the generated
group kernel maps `key - min` directly into the slot array.

This removes hash probing and key comparison; sparse domains keep open
addressing.

Column-key groups with direct column/count aggregates (including
multi-key or string-key groups) stay on host hash/sorted kernels and
skip LLVM group emission, cutting preparation cost; expression-bearing
aggregates keep the generated kernel.

String key hashing uses 8/4/2/1 byte word loads with length mixing instead
of a per-byte multiply chain.

### Tiled scan/filter fusion

`aigen_raw_tile_open` streams mapped TSV rows in 2048-row tiles
using reusable column buffers.

The host parses every projected field with the same strict type and
field-count validation, then invokes the compiled filter kernel on
the cache-hot tile columns.

`aigen_rel_policy_scan_filter_fuse` admits the fused path only when
a tile sample has at least 64 rows and at most half the rows pass.

Admitted tiles compact passing rows into dense output columns with
an identity selection map; rejected rows never materialize in full
scan arrays.

The raw parser keeps delimiter scanning in one tight SSE2 mask loop with
local field state, preserving exact errors and line numbers across tile
boundaries. High-pass filters keep the direct scan plus selection path.

### Tiled scan to operator streaming

When a scan feeds a single-consumer filter chain ending in a group or
join probe, the lane defers the chain and streams 2048-row tiles through
the filters directly into persistent group or join kernels.

Group kernels start output offsets from `io.out_rows` and carry sorted
group state through `io.group_last`; join probe kernels append from
`io.out_rows`. First-tile samples estimate rows and hash buckets.

Admission requires at least three scan columns and either a high-pass
sample or an estimated dense filter output of at least 12 MiB. Declined
chains and unsorted group violations fall back to scan/filter compaction.

### Streamed semi/anti join build-swap

When a semi/anti join has scan/filter chains on competing sides, the
lane durably selects the chain with the larger raw row bound to
stream.

The materialized opposite side is hashed as build, and generated
swapped probe kernels mark matching build rows in a bitmap so left-
schema output preserves exact order for both semi and anti joins.

Swapped kernels are generated only for eligible right-side scan/filter
chains with at least the minimum operator columns, avoiding compile cost on
unrelated joins. Declined swapped chains fall back to normal node replay.

### Lazy payload materialization

Selective fused paths defer non-predicate numeric payload columns after
the first 2048-row sample tile. Eager predicate columns and field counts
stay strictly validated on every row; deferred columns store slices and
decode only selected rows.

Scan/filter fusion decodes selected payload rows into dense output;
operator chains decode sparse physical-row buffers for group and
join terminals.

Eager scans keep the original raw field loop with no added branch
because lazy fields reuse the STR slice representation.

### Raw-domain predicate pushdown

Flat conjunctions of numeric/date column-vs-constant comparisons can run
directly over raw field slices before typed decoding.

Admission needs at least two predicate columns and a selective sample. The raw
filter keeps rows as dense slices, drops rejected rows before slice storage,
and still checks every row's field count and line number.

Unknown or malformed fields keep the row; the checked typed JIT filter runs
on kept rows, so exact errors and query semantics stay unchanged.

Single-column date predicates decline: lazy payload already defers their
payload and a paired probe showed a regression without this gate.

Q6 SF2 keeps 11,995,948 input rows with 227,633 candidates and removes the
separate JIT filter pass; other queries stay on the lazy/fusion path.
See `feedback/0154` and profile facts `raw_predicate`, `raw_rows`,
`raw_candidates`.

### Scan fan-out, liveness projection and bounded group domains

A scan with multiple consumer branches can run one tiled parse and
feed each branch's filter chain into its own persistent group state.
Group terminals reuse sorted or hash state across tiles;

sorted violations fall back to normal node execution.

Backward plan liveness marks scan columns never read by downstream
kernels as dead. Dead columns keep schema indices but allocate no value
arrays and skip raw field storage, while predicate columns and kernel
inputs remain live.

For single integer group keys, the lane scans the key bounds and sizes
buckets from the bounded key domain when it is smaller than the standard
input-row bucket count.

When the policy admits direct slots, the key span itself is the slot array
and group ids are reached without hashing, keeping dense group tables in
cache.

Literal LIKE segments of length two or more use an overlapping two-byte
SSE2 mask before checking remaining bytes, removing false first-byte
candidates from the search loop.

### Policy module, node profiles and bounded top-N

`src/aigen_rel_policy.c` centralizes pure runtime choices over normalized
facts: sorted group mode, hash/domain bucket counts, direct group-domain
admission and host group eligibility.

It also owns scan fan-out, join stream order, lazy admission and top-N
heap admission.

No policy function branches on a query name.

`aigen_rel_lane_run_profile` records rows, buckets, mode, selection
output and node wall time when explicitly requested; the normal lane
path never calls a clock.

`AIGEN_REL_PROFILE_OUT` makes the bench emit the profile JSON after
the timed window, so profiles cannot perturb measurement.

When `limit <= 1024` and `rows >= 4 * limit`, top-N selects with a
bounded heap of `limit` indices instead of sorting every row.

Comparisons break ties by logical row index, preserving the exact
output order of the stable full sort while avoiding the full row
index allocation.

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

Filter kernels evaluate the expression pool and write passing
physical row indices into a shared selection vector.

Join build/probe kernels hash composite keys into an open-addressed
head table with per-row chains and map selected build/probe rows to
their physical columns;

LEFT join emits unmatched left rows with right columns materialized
as zero/empty values.

Group kernels probe a linear-probing group table or take the sorted
sequential path, then update exact accumulators;

M3 adds string group keys, `SUM` result-scale overrides, boolean
arithmetic, `DIV_F64`, `LIKE` patterns, date-year extraction,
`SUBSTR` slices and constant group keys.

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

| Query | Scale | Raw MiB | ai-gen     | DuckDB      | aigen / DuckDB | Speedup | compile   | execute    | sink     | relMAD (ai / duck) | Evidence                                                                                                                                                                       |
| ----- | ----- | ------: | ---------: | ----------: | -------------: | ------: | --------: | ---------: | -------: | ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Q1    | SF1   | 227.2   | 318.798 ms | 2040.777 ms | 0.156214       | 6.401x  | 10.580 ms | 308.121 ms | 0.120 ms | 0.00367 / 0.01947  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q1-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q1-sf1.json)   |
| Q1    | SF2   | 454.2   | 623.386 ms | 3920.231 ms | 0.159018       | 6.289x  | 10.710 ms | 612.551 ms | 0.126 ms | 0.00100 / 0.01074  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q1-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q1-sf2.json)   |
| Q2    | SF1   | 24.0    | 43.790 ms  | 169.858 ms  | 0.257803       | 3.879x  | 20.806 ms | 22.703 ms  | 0.135 ms | 0.00448 / 0.00868  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 65.125 ms  | 333.554 ms  | 0.195244       | 5.122x  | 20.753 ms | 44.237 ms  | 0.145 ms | 0.00375 / 0.01403  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q2-sf2.json)   |
| Q3    | SF1   | 228.1   | 248.126 ms | 1493.656 ms | 0.166120       | 6.020x  | 12.222 ms | 235.745 ms | 0.100 ms | 0.00974 / 0.00995  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q3-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q3-sf1.json)   |
| Q3    | SF2   | 461.0   | 489.159 ms | 2836.662 ms | 0.172442       | 5.799x  | 12.124 ms | 477.011 ms | 0.105 ms | 0.00126 / 0.01679  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q3-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q3-sf2.json)   |
| Q4    | SF1   | 211.0   | 190.635 ms | 1166.368 ms | 0.163443       | 6.118x  | 9.593 ms  | 180.971 ms | 0.102 ms | 0.00266 / 0.00406  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q4-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q4-sf1.json)   |
| Q4    | SF2   | 425.6   | 385.874 ms | 2330.010 ms | 0.165610       | 6.038x  | 9.627 ms  | 376.065 ms | 0.106 ms | 0.00460 / 0.01784  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q4-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q4-sf2.json)   |
| Q5    | SF1   | 189.3   | 262.429 ms | 1322.965 ms | 0.198364       | 5.041x  | 20.537 ms | 241.791 ms | 0.092 ms | 0.00801 / 0.00809  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q5-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q5-sf1.json)   |
| Q5    | SF2   | 389.7   | 509.787 ms | 2685.097 ms | 0.189858       | 5.267x  | 20.549 ms | 489.130 ms | 0.101 ms | 0.00693 / 0.01210  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q5-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q5-sf2.json)   |
| Q6    | SF1   | 175.7   | 184.205 ms | 1152.293 ms | 0.159859       | 6.256x  | 7.502 ms  | 176.556 ms | 0.099 ms | 0.00446 / 0.00342  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q6-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q6-sf1.json)   |
| Q6    | SF2   | 351.2   | 355.096 ms | 2349.847 ms | 0.151115       | 6.617x  | 7.416 ms  | 347.450 ms | 0.101 ms | 0.00662 / 0.03301  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q6-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q6-sf2.json)   |
| Q7    | SF1   | 236.5   | 358.879 ms | 1518.469 ms | 0.236343       | 4.231x  | 23.439 ms | 335.693 ms | 0.102 ms | 0.00471 / 0.00364  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q7-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q7-sf1.json)   |
| Q7    | SF2   | 484.1   | 747.352 ms | 3117.959 ms | 0.239693       | 4.172x  | 23.478 ms | 723.984 ms | 0.106 ms | 0.00611 / 0.01086  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q7-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q7-sf2.json)   |
| Q8    | SF1   | 231.5   | 253.854 ms | 1604.375 ms | 0.158226       | 6.320x  | 23.648 ms | 230.099 ms | 0.102 ms | 0.00158 / 0.01987  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q8-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q8-sf1.json)   |
| Q8    | SF2   | 477.5   | 489.281 ms | 3137.838 ms | 0.155929       | 6.413x  | 23.414 ms | 465.767 ms | 0.109 ms | 0.00032 / 0.01424  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q8-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q8-sf2.json)   |
| Q9    | SF1   | 270.8   | 390.420 ms | 1984.135 ms | 0.196771       | 5.082x  | 22.261 ms | 367.644 ms | 0.120 ms | 0.00202 / 0.00392  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q9-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q9-sf1.json)   |
| Q9    | SF2   | 556.2   | 802.797 ms | 4062.851 ms | 0.197595       | 5.061x  | 22.318 ms | 780.412 ms | 0.123 ms | 0.00856 / 0.02755  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q9-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q9-sf2.json)   |
| Q10   | SF1   | 193.1   | 199.825 ms | 1342.194 ms | 0.148880       | 6.717x  | 15.715 ms | 183.999 ms | 0.109 ms | 0.00300 / 0.00612  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q10-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q10-sf1.json) |
| Q10   | SF2   | 390.9   | 389.683 ms | 2726.420 ms | 0.142929       | 6.996x  | 15.739 ms | 373.836 ms | 0.111 ms | 0.00180 / 0.00653  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q10-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q10-sf2.json) |
| Q11   | SF1   | 17.7    | 38.516 ms  | 146.928 ms  | 0.262139       | 3.815x  | 17.092 ms | 21.238 ms  | 0.169 ms | 0.00707 / 0.00673  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q11-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q11-sf1.json) |
| Q11   | SF2   | 36.7    | 59.698 ms  | 303.666 ms  | 0.196592       | 5.087x  | 16.925 ms | 42.658 ms  | 0.101 ms | 0.00272 / 0.00824  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q11-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q11-sf2.json) |
| Q12   | SF1   | 304.2   | 271.643 ms | 1861.678 ms | 0.145913       | 6.853x  | 12.313 ms | 259.152 ms | 0.101 ms | 0.00311 / 0.00626  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q12-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q12-sf1.json) |
| Q12   | SF2   | 611.9   | 533.449 ms | 3633.459 ms | 0.146816       | 6.811x  | 12.362 ms | 520.894 ms | 0.107 ms | 0.00175 / 0.00433  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q12-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q12-sf2.json) |
| Q13   | SF1   | 91.9    | 76.673 ms  | 447.630 ms  | 0.171286       | 5.838x  | 5.978 ms  | 70.570 ms  | 0.098 ms | 0.00744 / 0.01524  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q13-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q13-sf1.json) |
| Q13   | SF2   | 185.6   | 147.696 ms | 941.559 ms  | 0.156863       | 6.375x  | 5.980 ms  | 141.607 ms | 0.095 ms | 0.00245 / 0.00822  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q13-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q13-sf2.json) |
| Q14   | SF1   | 184.6   | 126.156 ms | 1228.878 ms | 0.102660       | 9.741x  | 9.248 ms  | 116.821 ms | 0.111 ms | 0.00591 / 0.00529  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q14-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q14-sf1.json) |
| Q14   | SF2   | 372.3   | 235.596 ms | 2325.677 ms | 0.101302       | 9.871x  | 9.356 ms  | 226.173 ms | 0.113 ms | 0.00188 / 0.00449  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q14-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q14-sf2.json) |
| Q15   | SF1   | 171.0   | 118.938 ms | 1129.279 ms | 0.105323       | 9.495x  | 12.374 ms | 106.378 ms | 0.099 ms | 0.00837 / 0.00507  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q15-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q15-sf1.json) |
| Q15   | SF2   | 348.1   | 234.601 ms | 2341.178 ms | 0.100206       | 9.979x  | 12.315 ms | 222.241 ms | 0.105 ms | 0.00281 / 0.00576  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q15-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q15-sf2.json) |
| Q16   | SF1   | 16.9    | 53.236 ms  | 144.659 ms  | 0.368007       | 2.717x  | 9.387 ms  | 42.399 ms  | 1.406 ms | 0.00542 / 0.01586  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q16-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q16-sf1.json) |
| Q16   | SF2   | 35.2    | 100.351 ms | 280.814 ms  | 0.357357       | 2.798x  | 9.311 ms  | 89.262 ms  | 1.820 ms | 0.00833 / 0.01366  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q16-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q16-sf2.json) |
| Q17   | SF1   | 125.5   | 188.253 ms | 981.230 ms  | 0.191854       | 5.212x  | 12.150 ms | 176.105 ms | 0.107 ms | 0.00272 / 0.00450  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q17-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q17-sf1.json) |
| Q17   | SF2   | 254.3   | 370.835 ms | 1970.673 ms | 0.188177       | 5.314x  | 12.617 ms | 358.133 ms | 0.106 ms | 0.00209 / 0.00577  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q17-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q17-sf2.json) |
| Q18   | SF1   | 210.7   | 196.554 ms | 1336.128 ms | 0.147107       | 6.798x  | 8.763 ms  | 187.750 ms | 0.111 ms | 0.00201 / 0.00633  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q18-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q18-sf1.json) |
| Q18   | SF2   | 426.2   | 383.241 ms | 2724.981 ms | 0.140640       | 7.110x  | 9.320 ms  | 373.717 ms | 0.124 ms | 0.00413 / 0.00445  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q18-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q18-sf2.json) |
| Q19   | SF1   | 259.3   | 241.521 ms | 1700.359 ms | 0.142041       | 7.040x  | 25.307 ms | 216.098 ms | 0.103 ms | 0.00235 / 0.00207  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q19-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q19-sf1.json) |
| Q19   | SF2   | 521.8   | 439.099 ms | 3262.987 ms | 0.134570       | 7.431x  | 25.280 ms | 413.753 ms | 0.110 ms | 0.00060 / 0.01669  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q19-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q19-sf2.json) |
| Q20   | SF1   | 181.7   | 169.303 ms | 1234.043 ms | 0.137194       | 7.289x  | 18.707 ms | 150.578 ms | 0.120 ms | 0.00279 / 0.00471  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 320.687 ms | 2492.174 ms | 0.128677       | 7.771x  | 18.698 ms | 301.702 ms | 0.135 ms | 0.00375 / 0.00727  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 320.394 ms | 1463.890 ms | 0.218865       | 4.569x  | 14.507 ms | 305.797 ms | 0.104 ms | 0.00316 / 0.00329  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.8   | 642.473 ms | 3029.729 ms | 0.212056       | 4.716x  | 14.523 ms | 627.831 ms | 0.107 ms | 0.00498 / 0.00880  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q21-sf2.json) |
| Q22   | SF1   | 29.0    | 42.930 ms  | 202.293 ms  | 0.212216       | 4.712x  | 15.773 ms | 27.034 ms  | 0.096 ms | 0.00355 / 0.00341  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q22-sf1.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q22-sf1.json) |
| Q22   | SF2   | 59.2    | 69.491 ms  | 394.811 ms  | 0.176010       | 5.681x  | 15.746 ms | 53.636 ms  | 0.100 ms | 0.00464 / 0.01380  | [receipt](receipts/native-fullchain-hostbranchless-2026-12-28/compare-rel-q22-sf2.json), [manifest](receipts/native-fullchain-hostbranchless-2026-12-28/manifest-q22-sf2.json) |

All 44 receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values. Ratios span
0.117987-0.387692 of DuckDB time (2.58x-8.48x faster).

The previous round's 44 receipts spanned
0.113113-0.376933 of DuckDB time; all 44 stayed
exact and eligible.

### What the numbers include

The timed window includes 6-25 ms of JIT
preparation and 29-1007 ms of source parse plus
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
  0.000060-0.000235; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.100-0.368x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `a674cdffe2206de74b982e5cd26d1fc685fac90a7cb3d409c164d5d2320ee45f` |
| Binary SHA-256    | `c566ec5ef61c21837565f3f334235c6ccc4e6115e58bc6a7b3b8dbce2fb03900` |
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
  --out .tmp/rel-fullchain-final-rawtables/compare-rel-q5-sf1.json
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
