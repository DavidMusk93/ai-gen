# Native full-chain engine (M0/M1/M2)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

On Q2, Q20 and Q21 at SF1/SF2, all six scenarios beat DuckDB end to end with
exact answers and quiet-verified paired receipts.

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
  byte for byte (Q2 decimal fields normalized to two places; Q20/Q21 exact
  strings and integers).
- **Rounds:** 11 alternating paired rounds on one pinned quiet core, with
  whole-host and core quiet checks before and after and a relMAD gate of 0.10
  or less.
- **Identity:** receipts bind the raw manifest SHA-256, table bytes/rows/SHA,
  `repo_digest`, `binary_sha256`, compiler, NUMA node, governor, affinity and
  the answer SHA-256.

### Raw input footprint

| Query | Scale | Raw TSV bytes | Rows       | Raw MiB |
| ----- | ----- | ------------: | ---------: | ------: |
| Q2    | SF1   | 25,153,082    | 1,010,030  | 24.0    |
| Q2    | SF2   | 51,757,203    | 2,020,030  | 49.4    |
| Q20   | SF1   | 190,501,358   | 7,011,240  | 181.7   |
| Q20   | SF2   | 392,327,481   | 14,018,021 | 374.2   |
| Q21   | SF1   | 223,254,034   | 7,511,240  | 212.9   |
| Q21   | SF2   | 456,917,811   | 15,018,021 | 435.7   |

Each mirror carries the query-referenced raw columns at full table
cardinality. Q2 adds `part` 200,000/400,000 rows, `supplier`
10,000/20,000, `partsupp` 800,000/1,600,000, `nation` 25 and `region` 5.

Q20/Q21 add `lineitem` 6,001,215/11,997,996 and `orders`
1,500,000/3,000,000 where applicable; slashes list SF1 / SF2.

## Architecture

M0 moves the raw source and streaming sink into the root engine. The source
maps the file read-only and parses only projected fields without per-row
allocation.

It stores strings as offset/length slices into the mapping and keeps exact
`i32`/`i64`/`f64`/`date`/`dec2` domains.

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
[group aggregate: SUM/COUNT/MIN/MAX, single or composite group keys]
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
accumulators.

`src/aigen_rel_tpch.c` declares Q2, Q20 and Q21 as generic operator graphs.

Q2:

- scan `region`, filter `r_name = 'EUROPE'`, join `nation` on `n_regionkey`
- join `supplier` on `s_nationkey`
- scan `part`, filter `p_size = 15 AND p_type ENDS 'BRASS'`
- join `partsupp` on `ps_partkey`, then join European suppliers on
  `ps_suppkey`
- group `MIN(ps_supplycost)` by `p_partkey`, join candidates again on the
  composite `(p_partkey, ps_supplycost)` key, top-100 and sink

Q20 adds a generic `PROJECT` node and uses:

- `nation` filter `n_name = 'CANADA'`, join `supplier` on `s_nationkey`
- `part` filter `p_name STARTS 'forest'`, join `partsupp` on `ps_partkey`,
  then semi-filter by Canadian suppliers on `ps_suppkey`
- `lineitem` filter on the 1994 ship-date range, join pairs on composite
  `(l_partkey, l_suppkey)`
- group `SUM(l_quantity)` by `(l_partkey, l_suppkey, ps_availqty)`, filter
  `ps_availqty * 200 > sum_qty`, semi join suppliers, project
  `(s_name, s_address)`, order by `s_name` and sink

Q21 uses grouped lineitem closure and half/anti style filters without
query-specific kernels:

- scan `lineitem`; filter late lines `l_receiptdate > l_commitdate`; group
  `COUNT(*)`, `MIN(l_suppkey)`, `MAX(l_suppkey)` by `l_orderkey` and keep
  single-late-supplier orders
- group full `lineitem` by `l_orderkey` with `MIN`/`MAX` supplier and keep
  multi-supplier orders
- join the two order sets, keep `orders` with `o_orderstatus = 'F'`, join
  Saudi Arabian suppliers on the unique late supplier, group
  `SUM(late_count)` by supplier key, join `s_name`, top-100 by
  `(numwait DESC, s_name)` and sink

`src/aigen_rel.c` is the generic row-at-a-time reference oracle over the same
plan and raw files; `scripts/compare_rel_tpch.py` owns the paired DuckDB
protocol and receipt identity.

## Results

Ratio is `aigen / DuckDB`, so values below 1 mean `ai-gen` is faster.
`compile` is JIT/module preparation; `execute` is raw TSV open/parse plus
the relational pipeline; `sink` is the TSV writer. All three are inside the
timed window.

| Query | Scale | Raw MiB | ai-gen      | DuckDB      | aigen / DuckDB | Speedup | compile   | execute     | sink     | relMAD (ai / duck) | Evidence                                                                                                                                         |
| ----- | ----- | ------: | ----------: | ----------: | -------------: | ------: | --------: | ----------: | -------: | ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| Q2    | SF1   | 24.0    | 92.035 ms   | 169.629 ms  | 0.542569       | 1.843x  | 28.998 ms | 62.902 ms   | 0.146 ms | 0.00198 / 0.01341  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4    | 158.175 ms  | 333.323 ms  | 0.474539       | 2.107x  | 29.001 ms | 128.977 ms  | 0.155 ms | 0.00178 / 0.01922  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q2-sf2.json)   |
| Q20   | SF1   | 181.7   | 620.575 ms  | 1220.844 ms | 0.508317       | 1.967x  | 31.023 ms | 589.419 ms  | 0.124 ms | 0.00132 / 0.00530  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q20-sf1.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2   | 1257.878 ms | 2560.801 ms | 0.491205       | 2.036x  | 31.026 ms | 1226.701 ms | 0.139 ms | 0.00306 / 0.01549  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q20-sf2.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9   | 1002.417 ms | 1470.294 ms | 0.681780       | 1.467x  | 34.179 ms | 968.044 ms  | 0.107 ms | 0.00472 / 0.00461  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q21-sf1.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.7   | 2114.742 ms | 3003.249 ms | 0.704151       | 1.420x  | 34.111 ms | 2080.599 ms | 0.110 ms | 0.00261 / 0.00966  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q21-sf2.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q21-sf2.json) |

All six receipts are `eligible: true`, exact against the DuckDB oracle, and
produce the recorded answer row counts and SHA-256 values.

### What the numbers include

The timed window includes 29-34 ms of JIT preparation and the 63-2081 ms
source parse plus pipeline. Even with preparation charged to every visit, all
six scenarios remain faster than DuckDB on the same raw files.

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
- Q2/Q20/Q21 at SF1/SF2 are covered by native full-chain receipts; the
  remaining 19 TPC-H shapes and Parquet source/sink reuse are M3 work. The
  legacy hand-written [raw TSV fair arm](fair-tpch.md) remains as a
  historical external baseline.
- The encoded 46-scenario suite still measures pre-closed inputs at
  0.000061-0.000248; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.475-0.704x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `34e3c7a4f649bfc457715415cd4d89702262fa264cab323300a6b1249c157b5b` |
| Binary SHA-256    | `f26f7cdca89258a90646e4d0854dfe7c7a59c5ed63475fb29addc6a597c41477` |
| Manifest Q2 SF1   | `ec25255170841d75e7bcd1543be78d16689131f48476a0e1a909a6d1e5bc9962` |
| Manifest Q2 SF2   | `b90a77e35eb5ca4733221daa86e8d78c3abde66f61796099b4e694e46cbb2291` |
| Manifest Q20 SF1  | `d43bc5f4da391dbfdb655f9d0877ad5847819f3f46be2ea296872888d0c57609` |
| Manifest Q20 SF2  | `c588d422de2c5fefe0e73de54f4bf2db7bc9aae37a3a33ac24c5a5857e991f85` |
| Manifest Q21 SF1  | `d60d2b68aa3f6f0fee0ad73fdd356f40ebf4faba63f9b6873493516592a69f19` |
| Manifest Q21 SF2  | `8eeb941bf54a9d9d51a5d1ea666c98d3a4852257e9e8c66aa16a58d211c996d5` |
| Compiler          | GCC 12.2.0 (`cc (Debian 12.2.0-14) 12.2.0`), `-O2 -g -DNDEBUG`     |
| Lane              | jitkit LLVM 14 C API, `opt_level=0`                                |
| DuckDB            | 2.0.1                                                              |

## Reproduce

```bash
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit \
  build/aigen_rel_bench build/test_rel_kernel
./build/test_rel_kernel

python3 scripts/compare_rel_tpch.py --query q2 \
  --raw-dir .tmp/fair-raw-sf1/q2 \
  --bench build/aigen_rel_bench \
  --rounds 11 --core 33 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final/compare-rel-q2-sf1.json

python3 scripts/compare_rel_tpch.py --query q20 \
  --raw-dir .tmp/fair-raw-sf1/q20 \
  --bench build/aigen_rel_bench \
  --rounds 11 --core 35 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final/compare-rel-q20-sf1.json

python3 scripts/compare_rel_tpch.py --query q21 \
  --raw-dir .tmp/fair-raw-sf1/q21 \
  --bench build/aigen_rel_bench \
  --rounds 11 --core 40 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final/compare-rel-q21-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`).

A LLVM lane gate under `make test-lane` (`tests/test_rel_kernel.c`) runs
Q2/Q20/Q21 fixture plans generic and native against the reference oracle.
