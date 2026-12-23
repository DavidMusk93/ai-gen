# Native full-chain engine (M0/M1)

The encoded suite times pre-closed columns, so it cannot claim same-input
engine speed. The native full-chain arm instead reads the shared raw TSV
files, runs a plan-driven relational pipeline generated into LLVM IR, and
writes a TSV answer.

On Q2 at SF1/SF2, both scales beat DuckDB end to end with exact answers and
quiet-verified paired receipts.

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
- **Exactness:** every round compares the emitted TSV rows against the oracle
  byte for byte after Q2 decimal normalization to two places.
- **Rounds:** 11 alternating paired rounds on one pinned quiet core, with
  whole-host and core quiet checks before and after and a relMAD gate of 0.10
  or less.
- **Identity:** receipts bind the raw manifest SHA-256, table bytes/rows/SHA,
  `repo_digest`, `binary_sha256`, compiler, NUMA node, governor, affinity and
  the answer SHA-256.

### Raw input footprint

| Scale | Raw TSV bytes | Rows      |
| ----- | ------------: | --------: |
| SF1   | 25,153,082    | 1,010,030 |
| SF2   | 51,757,203    | 2,020,030 |

The Q2 mirror carries the query-referenced raw columns at full table
cardinality: `part` 200,000/400,000 rows, `supplier` 10,000/20,000,
`partsupp` 800,000/1,600,000, `nation` 25 and `region` 5.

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

`src/aigen_rel_tpch.c` declares the Q2 plan as generic operators:

- scan `region`, filter `r_name = 'EUROPE'`, join `nation` on `n_regionkey`
- join `supplier` on `s_nationkey`
- scan `part`, filter `p_size = 15 AND p_type ENDS 'BRASS'`
- join `partsupp` on `ps_partkey`, then join European suppliers on
  `ps_suppkey`
- group `MIN(ps_supplycost)` by `p_partkey`, join candidates again on the
  composite `(p_partkey, ps_supplycost)` key, top-100 and sink

`src/aigen_rel.c` is the generic row-at-a-time reference oracle over the same
plan and raw files; `scripts/compare_rel_tpch.py` owns the paired DuckDB
protocol and receipt identity.

## Results

Ratio is `aigen / DuckDB`, so values below 1 mean `ai-gen` is faster.
`compile` is JIT/module preparation; `execute` is raw TSV open/parse plus
the relational pipeline; `sink` is the TSV writer. All three are inside the
timed window.

| Query | Scale | Raw MiB | ai-gen     | DuckDB     | aigen / DuckDB | Speedup | compile   | execute    | sink     | relMAD (ai / duck) | Evidence                                                                                                                                       |
| ----- | ----- | ------: | ---------: | ---------: | -------------: | ------: | --------: | ---------: | -------: | ------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| Q2    | SF1   | 24.0    | 91.457 ms  | 167.839 ms | 0.544908       | 1.835x  | 28.838 ms | 62.489 ms  | 0.142 ms | 0.00281 / 0.02178  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q2-sf1.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q2-sf1.json) |
| Q2    | SF2   | 49.4    | 158.442 ms | 338.589 ms | 0.467947       | 2.137x  | 28.994 ms | 128.721 ms | 0.158 ms | 0.00355 / 0.01866  | [receipt](receipts/native-fullchain-2026-12-23/compare-rel-q2-sf2.json), [manifest](receipts/native-fullchain-2026-12-23/manifest-q2-sf2.json) |

Both receipts are `eligible: true`, exact against the DuckDB oracle, and
produce 100 answer rows with recorded answer SHA-256 values.

### What the numbers include

The timed window includes the 29 ms JIT preparation and the 62-129 ms source
parse plus pipeline. Even with preparation charged to every visit, both
scales remain faster than DuckDB on the same raw files.

The Q2 answer is verified against both the generic C reference runner and
DuckDB each round; no encoded, filtered, closed or precomputed input is read.

## Fairness boundaries

- Both engines run single-threaded on one quiet core of one Xeon Platinum
  8336C (NUMA node 1, `performance` governor); DuckDB uses 2.0.1 with
  `threads=1`, `preserve_insertion_order=false` and `memory_limit=32GB`.
- Mirrors hold the query-referenced raw columns, not all TPC-H table columns;
  both engines read the identical TSV bytes verified by SHA-256.
- `ai-gen` includes plan finalization and JIT preparation in the timer and
  excludes only process startup and the pre-timer reference oracle. DuckDB
  includes SQL text dispatch, planning and execution.
- Only Q2 at SF1/SF2 is covered by the native full-chain receipts so far.
  Q20/Q21 (M2) and the remaining TPC-H shapes (M3) are still open; the legacy
  hand-written [raw TSV fair arm](fair-tpch.md) remains as a historical
  external baseline.
- The encoded 46-scenario suite still measures pre-closed inputs at
  0.000060-0.000250; those ratios are not same-input engine speed. The
  same-input full-chain ratios above are 0.468-0.545x.

### Source identity

| Field             | Value                                                              |
| ----------------- | ------------------------------------------------------------------ |
| Repository digest | `4dcea52ea7ffd1f5dc405576183409dd3845b626d4abe9f2d62738c28d47f85a` |
| Binary SHA-256    | `4c013d4c416f359cb0c4041cb1b8af69237caf8aa8a6920ae0a4220ee7ce98fa` |
| Manifest Q2 SF1   | `ec25255170841d75e7bcd1543be78d16689131f48476a0e1a909a6d1e5bc9962` |
| Manifest Q2 SF2   | `b90a77e35eb5ca4733221daa86e8d78c3abde66f61796099b4e694e46cbb2291` |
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
  --rounds 11 --core 35 --memory-limit 32GB \
  --out .tmp/rel-fullchain-final/compare-rel-q2-sf1.json
```

The raw TSV files and manifests are generated under `.tmp/` and are not
committed; the comparison needs a Python environment with `duckdb==2.0.1`.

The source, sink and relational engines have unit gates under `make test`
(`tests/test_raw.c`, `tests/test_rel.c`) and a LLVM lane gate under
`make test-lane` (`tests/test_rel_kernel.c`).
