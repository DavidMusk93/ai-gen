# Input-aligned TPC-H fair arm

The declared 46-scenario suite times encoded, query-specific inputs. This fair
arm instead asks how fast the same queries are when both engines read identical
raw TSV files.

Both paths parse source at runtime, execute standard TPC-H semantics and write
a TSV answer.

After optimizing the raw source and query path, `ai-gen` lands at
0.258x-0.324x of DuckDB time (3.09x-3.87x faster) with exact answers and
quiet-verified receipts.

## Protocol

- **Shared input:** both engines read the exact same headerless TSV files in
  the same raw directory. Files come from raw TPC-H mirror columns with full
  row cardinality; no query-specific flags, closures, ranks, filters or
  derived keys are exported.
- **Raw columns:** each mirror carries the raw columns referenced by that
  query at full table cardinality; rows removed by query predicates are not
  prefiltered out.
- **Source path:** the generic C raw source memory-maps each file, parses typed
  columns directly without per-field temporary allocations, uses read-only
  maps for numeric-only tables and private writable maps for string columns,
  and dispatches hot numeric schemas to typed fast paths with a generic
  fallback. The TSV sink writes canonical rows and counts bytes.
- **Timed window:** `ai-gen` times the whole `aigen_fair_bench` run from
  source open through query and sink close; process startup is outside the
  timer. DuckDB times `COPY (WITH read_csv(...) <SQL>) TO out`, including CSV
  parsing, SQL dispatch/planning/execution and TSV write.
- **Oracle and warmup:** both paths warm up first and are checked against a
  DuckDB in-memory oracle before and after every timed round; oracle fetch
  and warmup are outside the timer.
- **Exactness:** every round compares the emitted TSV rows against the oracle
  byte for byte after Q2 decimal normalization to two places.
- **Rounds:** 11 alternating paired rounds on one pinned quiet core, with
  quiet checks before and after and a relMAD gate of 0.10 or less.
- **Identity:** receipts bind the raw manifest SHA-256, table bytes/rows/SHA,
  `fair_source_digest`, binary SHA-256, compiler, NUMA node, governor,
  affinity and the unchanged repository digest.

### Input footprint

- SF1 raw TSV totals 24.0-212.9 MiB per query; SF2 totals 49.4-435.7 MiB.
- Largest tables: `lineitem` 6,001,215 / 11,997,996 rows; `orders`
  1,500,000 / 3,000,000; `partsupp` 800,000 / 1,600,000; `part` 200,000 / 400,000.
- Smaller tables: `supplier` 10,000 / 20,000; `nation` 25; `region` 5. Slashes
  list SF1 / SF2.

## Results

Ratio is `aigen / duckdb`, so values below 1 mean `ai-gen` is faster.

| Query | Scale | Raw TSV MiB | ai-gen     | DuckDB      | aigen / DuckDB | Answer rows | relMAD (ai / duck) | Evidence                                                                                                                                                      |
| ----- | ----- | ----------: | ---------: | ----------: | -------------: | ----------: | ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q2    | SF1   | 24.0        | 48.944 ms  | 167.086 ms  | 0.292924       | 100         | 0.00244 / 0.02162  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q2-sf1.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4        | 99.413 ms  | 327.950 ms  | 0.303136       | 100         | 0.00349 / 0.01785  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q2-sf2.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q2-sf2.json)   |
| Q20   | SF1   | 181.7       | 381.337 ms | 1215.908 ms | 0.313623       | 186         | 0.00306 / 0.00602  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q20-sf1.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2       | 810.591 ms | 2501.280 ms | 0.324070       | 367         | 0.00361 / 0.00355  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q20-sf2.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9       | 379.251 ms | 1467.792 ms | 0.258382       | 100         | 0.00425 / 0.00322  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q21-sf1.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.7       | 824.849 ms | 3026.403 ms | 0.272551       | 100         | 0.00376 / 0.00946  | [receipt](receipts/fair-input-aligned-opt-2026-12-23/compare-fair-q21-sf2.json), [manifest](receipts/fair-input-aligned-opt-2026-12-23/manifest-q21-sf2.json) |

All six receipts are `eligible: true`: quiet checks pass before and after,
and both relMAD values stay at or below 0.10.

The baseline unoptimized fair arm remains under
`docs/receipts/fair-input-aligned-2026-12-22/`; it ran at 1.043x-1.292x of
DuckDB.

The optimized source path cuts `ai-gen` time by 3.5x-4.1x and moves all three
queries to 3.1x-3.9x faster than DuckDB on the same input.

### How this compares with the encoded suite

Encoded-suite ratios for Q2/Q20/Q21 are 0.000148-0.000914, or
1094.51x-6735.44x. On the same raw input files and timed source/sink path the
optimized fair ratios are 0.258x-0.324x, still far from the encoded numbers.

The >1000x figure measures pre-closed encoded rows against full standard SQL,
not same-input engine speed.

The fair arm still parses 24.0-435.7 MiB of raw TSV and scans 6.0M/12.0M
`lineitem` rows, completing SF1 in 48.9-381.3 ms and SF2 in 99.4-824.8 ms.
The encoded suite times 0.011-0.022 ms over 186-4,141 pre-closed rows.

Q20 remains the slowest fair ratio at 0.314x-0.324x; Q21 is fastest at
0.258x-0.273x, and Q2 sits between them at 0.293x-0.303x.

## Fairness boundaries

- `ai-gen` implements Q2/Q20/Q21 over generic raw source and sink primitives
  in C; it does not include a SQL parser, planner or JIT here. DuckDB includes
  SQL dispatch/planning/execution. This is a same-input data-path comparison
  for three queries, not a full SQL-engine comparison.
- The raw source applies generic schema-specialized numeric fast paths and a
  generic typed fallback; both engines still parse the same bytes and write the
  same answer contract.
- Mirrors hold the query-referenced raw columns, not all TPC-H table columns;
  both engines read the identical TSV bytes verified by SHA-256.
- `ai-gen` process startup is excluded; DuckDB runs in-process with
  `threads=1`, `preserve_insertion_order=false` and `memory_limit=32GB`.
- Host is one Xeon Platinum 8336C with 128 logical CPUs; SF1 uses core 40,
  SF2 core 44, both on NUMA node 1 with the `performance` governor. The C
  binary is built by GCC 12.2.0 from `fair/Makefile`; DuckDB is 2.0.1.
- Only Q2, Q20 and Q21 at SF1/SF2 single-thread are covered; the remaining
  19 shapes have no fair-arm receipt yet.

### Source identity

| Field               | Value                                                              |
| ------------------- | ------------------------------------------------------------------ |
| Repository digest   | `44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f` |
| Fair source digest  | `b01eb851102cb37cfd9b063b0379580be5d6312669e04f5edfa748f3ad5baf2c` |
| Fair binary SHA-256 | `3746bffeb8d0a7c0eeb21a90bb9ced125e5dcd487490a4c6cda416a4e0c957e6` |
| Compiler            | GCC 12.2.0 (`cc (Debian 12.2.0-14) 12.2.0`), `-O2 -g -DNDEBUG`     |
| DuckDB              | 2.0.1                                                              |

The root `include/`, `src/`, `scripts/`, `tests/` and `Makefile` are unchanged,
so the encoded-suite digest and all 46 suite receipts remain valid.

The fair subtree has its own `fair_source_digest` covering `fair/include/*.h`,
`fair/src/*.c`, `fair/scripts/*.py` and `fair/Makefile`.

## Reproduce

```bash
make -C fair clean test

python3 fair/scripts/export_fair_raw.py --query q21 --scale 1 \
  --mirror-dir .tmp --raw-dir .tmp/fair-raw-sf1/q21 \
  --manifest .tmp/fair-raw-sf1/q21/manifest.json

python3 fair/scripts/compare_fair_tpch.py --query q21 \
  --raw-dir .tmp/fair-raw-sf1/q21 --bench fair/build/aigen_fair_bench \
  --rounds 11 --core 40 --memory-limit 32GB \
  --out .tmp/fair-input-aligned-opt/compare-fair-q21-sf1.json
```

The compare command needs a Python environment with `duckdb==2.0.1`; the raw
TSV files and their manifests are generated into `.tmp/` and are not committed.
