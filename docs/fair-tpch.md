# Input-aligned TPC-H fair arm (legacy hand-written baseline)

The declared 46-scenario suite times encoded, query-specific inputs. This fair
arm instead asks how fast the same queries are when both engines read identical
raw TSV files.

Its query kernels are hand-written C in `fair/` and remain as a historical
external baseline.

The native plan-driven successor lives in
[native-fullchain.md](native-fullchain.md) and covers 13 TPC-H queries
(Q1, Q2, Q3, Q4, Q6, Q10, Q11, Q12, Q15, Q18, Q19, Q20, Q21) at SF1/SF2
with 0.477x-0.732x DuckDB time.

Both paths parse source at runtime, execute standard TPC-H semantics and write
a TSV answer. For Q2, Q20 and Q21 at SF1/SF2, `ai-gen` lands at 1.043x-1.292x
of DuckDB time (4.3%-29.2% slower) with exact answers and quiet-verified receipts.

## Protocol

- **Shared input:** both engines read the exact same headerless TSV files in
  the same raw directory. Files come from raw TPC-H mirror columns with full
  row cardinality; no query-specific flags, closures, ranks, filters or
  derived keys are exported.
- **Raw columns:** each mirror carries the raw columns referenced by that
  query at full table cardinality; rows removed by query predicates are not
  prefiltered out.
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

Ratio is `aigen / duckdb`, so values above 1 mean `ai-gen` is slower.

| Query | Scale | Raw TSV MiB | ai-gen      | DuckDB      | aigen / DuckDB | Answer rows | relMAD (ai / duck) | Evidence                                                                                                                                              |
| ----- | ----- | ----------: | ----------: | ----------: | -------------: | ----------: | ------------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q2    | SF1   | 24.0        | 173.772 ms  | 166.637 ms  | 1.042821       | 100         | 0.00110 / 0.01428  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q2-sf1.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q2-sf1.json)   |
| Q2    | SF2   | 49.4        | 349.564 ms  | 330.771 ms  | 1.056816       | 100         | 0.00112 / 0.01258  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q2-sf2.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q2-sf2.json)   |
| Q20   | SF1   | 181.7       | 1581.014 ms | 1223.933 ms | 1.291749       | 186         | 0.00122 / 0.00628  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q20-sf1.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q20-sf1.json) |
| Q20   | SF2   | 374.2       | 3160.444 ms | 2490.070 ms | 1.269219       | 367         | 0.00216 / 0.00746  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q20-sf2.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q20-sf2.json) |
| Q21   | SF1   | 212.9       | 1559.455 ms | 1461.490 ms | 1.067031       | 100         | 0.00181 / 0.00548  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q21-sf1.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q21-sf1.json) |
| Q21   | SF2   | 435.7       | 3151.728 ms | 2994.661 ms | 1.052449       | 100         | 0.00214 / 0.00854  | [receipt](receipts/fair-input-aligned-2026-12-22/compare-fair-q21-sf2.json), [manifest](receipts/fair-input-aligned-2026-12-22/manifest-q21-sf2.json) |

All six receipts are `eligible: true`: quiet checks pass before and after,
and both relMAD values stay at or below 0.10.

### How this compares with the encoded suite

Encoded-suite ratios for Q2/Q20/Q21 are
0.000059-0.000237, or
4221.40x-16991.20x. On the same raw input files and timed source/sink path those
ratios are 1.043x-1.292x.

The >1000x figure measures pre-closed encoded rows against full standard SQL,
not same-input engine speed.

The fair arm still spends seconds parsing 181.7-435.7 MiB of TSV and scanning
6.0M/12.0M `lineitem` rows. The encoded suite times 0.003-0.017 ms over
186-8,147 pre-closed probe rows.

On the raw path Q20 shows the widest gap at 26.9%-29.2%; Q2/Q21 stay within
4.3%-6.7%.

## Fairness boundaries

- `ai-gen` implements Q2/Q20/Q21 over generic raw source and sink primitives
  in C; it does not include a SQL parser, planner or JIT here. DuckDB includes
  SQL dispatch/planning/execution. This is a same-input data-path comparison
  for three queries, not a full SQL-engine comparison.
- Mirrors hold the query-referenced raw columns, not all TPC-H table columns;
  both engines read the identical TSV bytes verified by SHA-256.
- `ai-gen` process startup is excluded; DuckDB runs in-process with
  `threads=1`, `preserve_insertion_order=false` and `memory_limit=32GB`.
- Host is one Xeon Platinum 8336C with 128 logical CPUs; SF1 uses core 40,
  SF2 core 44, both on NUMA node 1 with the `performance` governor. The C
  binary is built by GCC 12.2.0 from `fair/Makefile`; DuckDB is 2.0.1.
- Only Q2, Q20 and Q21 at SF1/SF2 single-thread are covered; the remaining
  19 shapes have no fair-arm receipt yet.
- The native plan-driven full-chain engine supersedes this hand-written path
  for native claims; 13-query SF1/SF2 receipts are in
  [native-fullchain.md](native-fullchain.md).

### Source identity

| Field               | Value                                                              |
| ------------------- | ------------------------------------------------------------------ |
| Repository digest   | `44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f` |
| Fair source digest  | `04785d4f0036b9e269a5671b01c98ec8b6a048ba870cda852d88ad1b8e6fa2f4` |
| Fair binary SHA-256 | `a4ecf3914a5eb21089820102cd94b08904f12bfe5e3036e70cbc8e5f60078362` |
| Compiler            | GCC 12.2.0 (`cc (Debian 12.2.0-14) 12.2.0`), `-O2 -g -DNDEBUG`     |
| DuckDB              | 2.0.1                                                              |

The repository digest above is the historical source identity at the time this
hand-written baseline was measured; the root tree has since moved on to the
native full-chain engine.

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
  --out .tmp/fair-input-aligned-final/compare-fair-q21-sf1.json
```

The compare command needs a Python environment with `duckdb==2.0.1`; the raw
TSV files and their manifests are generated into `.tmp/` and are not committed.
