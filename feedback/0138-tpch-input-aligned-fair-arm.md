---
id: "0138"
title: "TPC-H input-aligned fair arm: shared raw TSV source, standard semantics and TSV sink"
status: done
priority: P1
area: [tpch, fairness, raw-source, tsv-sink, q2, q20, q21, methodology]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Test whether the encoded-suite >1000x Q2/Q20/Q21 ratios survive input alignment by timing identical raw TSV parsing, standard query semantics and TSV sink write for ai-gen and DuckDB"
compat: "Adds an independent fair/ subtree, fair receipts and fair manifests. Root include/src/scripts/tests/Makefile are unchanged, so the declared 46-scenario encoded suite keeps digest 44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f. Fair receipts bind fair_source_digest 04785d4f0036b9e269a5671b01c98ec8b6a048ba870cda852d88ad1b8e6fa2f4 plus the unchanged repo digest."
---

# TPC-H input-aligned fair arm

## Summary

After 0137, the encoded suite was terminal at 46 scenarios with
`general-tpch-sota`. The open fairness question was whether the >1000x ratios
for Q2, Q20 and Q21 survive input alignment.

This round adds a separate `fair/` arm with a generic raw TSV source, a typed
TSV sink, Q2/Q20/Q21 implementations and a paired DuckDB `COPY` comparator.

Both engines read identical full-cardinality raw TSV files; both timed windows
include source parse, standard query semantics and TSV sink write.

All six SF1/SF2 receipts are exact, quiet-verified and eligible. `ai-gen` lands
at 1.043x-1.292x of DuckDB time (4.3%-29.2% slower): the >1000x advantage does
not survive input alignment.

The encoded-suite digest and its 46 receipts stay valid because `fair/` is
outside the root `SOURCE_GLOBS`; fair receipts bind their own source digest.

### Exploration 1 (accepted): raw TSV source and sink primitives

- `fair/include/aigen_raw_source.h` and `fair/src/aigen_raw_source.c` parse
  headerless TSV lines into typed column arrays: `i32`, `i64`, `f64`, `date`
  (epoch days), `dec2` (integer cents) and `str`, with explicit errors on
  malformed fields.
- `fair/include/aigen_tsv_sink.h` and `fair/src/aigen_tsv_sink.c` write
  canonical TAB rows, two-place decimals, and count output rows and bytes.
- `fair/src/aigen_fair_bench.c` runs Q2/Q20/Q21 semantics over these generic
  primitives and times the whole run from main start through sink close;
  process startup is outside the timer.

### Exploration 2 (accepted): input-aligned paired comparison

- `fair/scripts/export_fair_raw.py` exports raw TPC-H mirror columns to
  headerless TSV with full row cardinality and writes a manifest with rows,
  bytes, file SHA-256, column types and mirror SHA-256.
- `fair/scripts/compare_fair_tpch.py` verifies every raw file hash, builds
  DuckDB `read_csv` CTEs with explicit columns, checks exact rows, runs 11
  alternating paired rounds on one quiet core and times DuckDB through
  `COPY (WITH ... SQL) TO out`.
- Each round checks exact `ai-gen` and DuckDB output against the in-memory
  oracle; Q2 decimal strings are canonicalized to two places. Warmup and
  oracle fetch are outside the timer.
- Receipts bind manifest SHA-256, `fair_source_digest` (including
  `fair/Makefile`), binary SHA-256, GCC version, NUMA node, scaling governor
  and the unchanged repository digest.

## Architecture / Flow

```text
+-------------------------------------+
| layer: raw input                    |
| headerless TSV from mirror columns  |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: ai-gen source + sink         |
| typed parse -> query -> TSV sink    |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: paired fair comparison       |
| same files, exact rows, 11 rounds   |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: fair-arm verdict             |
| 1.043x-1.292x DuckDB time           |
+-------------------------------------+
```

## Code and receipt targets

| Target                                         | Change                                             |
| ---------------------------------------------- | -------------------------------------------------- |
| `fair/include/aigen_raw_source.h`              | Typed raw TSV table API                            |
| `fair/src/aigen_raw_source.c`                  | Headerless TSV parsing and validation              |
| `fair/include/aigen_tsv_sink.h`                | TSV sink API                                       |
| `fair/src/aigen_tsv_sink.c`                    | Canonical TSV output and counters                  |
| `fair/src/aigen_fair_bench.c`                  | Q2/Q20/Q21 query path over source and sink         |
| `fair/scripts/export_fair_raw.py`              | Raw mirror TSV export and manifest                 |
| `fair/scripts/compare_fair_tpch.py`            | Exact paired DuckDB `COPY` comparison and receipts |
| `fair/tests/test_raw.c`, `test_fair_tools.py`  | Raw source/sink and Q2/Q20/Q21 fixture guards      |
| `fair/Makefile`                                | Independent build and `make -C fair test` gate     |
| `docs/receipts/fair-input-aligned-2026-12-22/` | Six compare receipts and six raw manifests         |

## Verification gates

- `make -C fair clean test`: raw source/sink fixture checks and three
  Q2/Q20/Q21 bench fixtures pass.
- All six remote comparisons run 11 alternating rounds, quiet before/after,
  relMAD <= 0.10 and exact row equality against the DuckDB oracle.
- `md-lint check docs/fair-tpch.md feedback/0138-tpch-input-aligned-fair-arm.md`,
  `make lint-docs`, and `python3 scripts/check-public-tree.py`.
- Root repository digest remains
  `44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f`.

## Results

Ratio is `aigen / duckdb`; above 1 means `ai-gen` is slower.

| Query | Scale | ai-gen      | DuckDB      | aigen / DuckDB | relMAD (ai / duck) | Rows | Exact |
| ----- | ----- | ----------: | ----------: | -------------: | ------------------ | ---: | ----- |
| Q2    | SF1   | 173.772 ms  | 166.637 ms  | 1.042821       | 0.00110 / 0.01428  | 100  | true  |
| Q2    | SF2   | 349.564 ms  | 330.771 ms  | 1.056816       | 0.00112 / 0.01258  | 100  | true  |
| Q20   | SF1   | 1581.014 ms | 1223.933 ms | 1.291749       | 0.00122 / 0.00628  | 186  | true  |
| Q20   | SF2   | 3160.444 ms | 2490.070 ms | 1.269219       | 0.00216 / 0.00746  | 367  | true  |
| Q21   | SF1   | 1559.455 ms | 1461.490 ms | 1.067031       | 0.00181 / 0.00548  | 100  | true  |
| Q21   | SF2   | 3151.728 ms | 2994.661 ms | 1.052449       | 0.00214 / 0.00854  | 100  | true  |

### Encoded-suite comparison

| Query | Scale | Encoded ratio | Fair ratio | Encoded speedup withdrawn as engine claim |
| ----- | ----- | ------------: | ---------: | ----------------------------------------- |
| Q2    | SF1   | 0.000914      | 1.042821   | yes                                       |
| Q2    | SF2   | 0.001130      | 1.056816   | yes                                       |
| Q20   | SF1   | 0.000219      | 1.291749   | yes                                       |
| Q20   | SF2   | 0.000201      | 1.269219   | yes                                       |
| Q21   | SF1   | 0.000148      | 1.067031   | yes                                       |
| Q21   | SF2   | 0.000125      | 1.052449   | yes                                       |

Q20 has the widest fair gap at 26.9%-29.2%; Q2/Q21 stay within 4.3%-6.7%.
The fair path parses 181.7-435.7 MiB of raw TSV and scans 6.0M/12.0M
`lineitem` rows, while the encoded suite times 0.011-0.022 ms over
186-4,141 pre-closed rows.

## Decision log

| Observation                                              | Decision                                                                   |
| -------------------------------------------------------- | -------------------------------------------------------------------------- |
| Encoded suite >1000x compares pre-closed rows vs SQL     | Add an independent input-aligned fair arm                                  |
| Same raw TSV plus timed source/query/sink removes >1000x | Report 1.043x-1.292x as the fair-arm result and bound SOTA to suite        |
| Fair code and receipts need separate identity            | Keep `fair/` outside root globs; bind `fair_source_digest` and repo digest |

## Remaining Unknowns

- `ai-gen` implements Q2/Q20/Q21 semantics over generic raw source/sink
  primitives; it has no SQL parser, planner or JIT in this arm. DuckDB includes
  SQL dispatch/planning/execution, so this is not a full SQL-engine comparison.
- Mirrors contain the query-referenced raw columns with full row cardinality,
  not every column of every TPC-H table.
- Only the three historically >1000x queries at SF1/SF2 single-thread are
  covered; the other 19 shapes have no fair-arm receipt yet.
- The encoded suite's terminal verdict stays bounded to its declared encoded
  contract; it is not evidence of same-input engine speedup.
