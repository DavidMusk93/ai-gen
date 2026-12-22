---
id: "0104"
title: "Parquet write vertical slice: IO-first feature selection, Snappy writer and exact roundtrip"
status: done
priority: P1
area: [parquet, io, write, snappy, encoding, features, dynamic-orchestration, q6]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Extend the Parquet vertical slice to the write path with IO as a first-class axis: pure-C Parquet V1 writer, Snappy compressor, dictionary/plain feature probe, IO-aware byte budget selection and external DuckDB readback receipts"
compat: "Adds aigen_parquet_write core, write bench, writer tests, bench/compare write tools and auto_plan byte-budget/io policy support; refreshes suite receipts at the new source digest. Existing read/flow/join contracts stay unchanged. TPC-H completeness remains 4 of 22 and general_sota stays false."
---

# Parquet write vertical slice: IO-first feature selection, Snappy writer and exact roundtrip

## Summary

Motivation first: ai-gen's core is JIT dynamic orchestration over workload
and data features, with CPU, memory and IO as one evidence surface.

After the Parquet read slice in feedback 0103, this round adds the write
slice and makes IO explicit in encoding selection and receipts: bytes
written, file size, bytes per row and write throughput.

### Writer and feature probe

1. **Pure-C Parquet V1 writer** writes flat required Q6 columns from compact
   AIGFLOW1 data (`l_shipdate` INT32, `l_quantity` DOUBLE,
   `l_extendedprice` DOUBLE, `l_discount` DOUBLE) with dictionary or PLAIN
   pages, RLE/bit-packed dictionary indices, Snappy compression and exact
   Thrift compact metadata/footer. Output is read back by ai-gen's reader,
   pyarrow metadata and DuckDB `read_parquet`.
2. **Write feature probe** counts exact unique values for the bounded ship,
   quantity and discount domains and samples price cardinality; columns whose
   cardinality is at most half the rows are recommended for dictionary
   encoding. On real lineitem data it recommends dictionary for ship/qty/disc
   and plain for price (`dict mask 0xb`).
3. **IO-aware selection**: `bench_parquet_write.py` measures paired strategies
   (`plain_snappy`, `adaptive_snappy`, `adaptive_raw`) and records bytes and
   write time. `auto_plan.py` gained an explicit `byte_budget_percent` policy
   (5% in this slice) that rejects byte-inefficient candidates before ranking
   latency, so a faster but much larger file cannot win by trading IO bytes
   for CPU time.
4. **Snappy writer and performance**: the first bit-by-bit packing prototype
   took 1113 ms and 51.78 MB; replacing per-bit loops with group accumulators
   and direct page buffers cut write time to about 400 ms at the same 51.78 MB
   footprint, matching DuckDB's 51.86 MB and beating its 444 ms COPY in the
   pinned single-core comparison. External DuckDB readback matches exact Q6
   atoms/count.

### Receipts

Write strategy grid on core 47 (7 alternating rounds, byte budget 5%):

| Scenario | plain snappy             | adaptive snappy         | adaptive raw            | auto-plan choice |
| -------- | -----------------------: | ----------------------: | ----------------------: | ---------------- |
| SF1      | 543.230 ms / 75.221 MB   | 401.900 ms / 51.782 MB  | 139.435 ms / 65.017 MB  | adaptive_snappy  |
| SF2      | 1104.387 ms / 150.387 MB | 819.905 ms / 103.523 MB | 291.705 ms / 129.986 MB | adaptive_snappy  |

`adaptive_raw` is fastest but 25.6% larger; `plain_snappy` is 45.3% larger.
The declared 5% byte budget rejects both, so auto-plan chooses
`adaptive_snappy` without trading IO bytes for CPU time.

DuckDB COPY comparison on core 47 (11 alternating pairs, exact Q6 readback):

| Scenario | ai-gen adaptive_snappy | DuckDB COPY | time ratio | ai-gen bytes | DuckDB bytes | byte ratio | relMAD ai-gen/DuckDB |
| -------- | ---------------------: | ----------: | ---------: | -----------: | -----------: | ---------: | -------------------: |
| SF1      | 402.002 ms             | 443.958 ms  | 0.905496   | 51,781,517   | 51,860,307   | 0.998481   | 0.0060/0.0048        |
| SF2      | 810.854 ms             | 900.549 ms  | 0.900399   | 103,523,284  | 103,683,163  | 0.998459   | 0.0045/0.0057        |

Both receipts are quiet-eligible and exact against DuckDB readback (SF1
1231410782283 atoms / 114160 count; SF2 2460935814185 atoms / 227679 count).

The timed ai-gen scope starts from preloaded compact columns and includes
dictionary build, page encoding, Snappy compression and buffered file
write/close; DuckDB COPY times in-memory table scan, encode, compression

and file write; process startup, input load, feature probe, warmup and
read-back verification are excluded for both. Receipts are archived under
`docs/receipts/parquet-write-io-2026-12-19/`.

The refreshed ten-scenario TPC-H suite under
`docs/receipts/tpch-suite-write-2026-12-19/` binds source digest
`8980bca63a9d4b93d855573fecdc8cf47a0712e2a47b50af9a6a82f1058ef995` and

reports zero unresolved items, ten wins, geometric mean 0.105073 (9.52x),
worst 0.223197, complete queries `[q1, q3, q4, q6]`, still
bounded-specialized-suite with `general_sota=false`; quiet cores are

recorded per receipt.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: compact input and feature probe                          |
| AIGFLOW1 -> bounded cardinalities and price sample              |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: write candidate plan                                     |
| dictionary mask + codec + row groups; IO byte budget 5 percent  |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Parquet V1 writer and evidence                           |
| pages -> Snappy -> footer -> readback + DuckDB exact + bytes    |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Row group rows, dictionary mask and codec are explicit candidate knobs;
  future rounds can add page-size sweeps, sync strategies and column
  projection without changing the writer contract.
- The byte budget is a general auto-plan policy: any receipt with byte sizes
  and `byte_budget_percent` gets IO-constrained latency selection.
- Writer verification uses both ai-gen roundtrip and DuckDB external readback;
  pyarrow metadata verifies Thrift/Parquet compatibility.

## Code and receipt targets

| Target                                                                                     | Change                                                                         |
| ------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------ |
| `include/aigen_parquet_write.h`, `src/aigen_parquet_write.c`                               | Parquet V1 writer, dictionary/plain encoding, Snappy compressor, feature probe |
| `src/aigen_parquet_write_bench.c`                                                          | One-lane writer bench with roundtrip verification, bytes/throughput and perf   |
| `scripts/bench_parquet_write.py`, `scripts/compare_parquet_write.py`                       | Paired strategy grid, auto-plan input and DuckDB COPY comparison               |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py`                                          | Byte-budget IO policy and write grid acceptance                                |
| `tests/test_parquet_write.c`, `tests/test_parquet_tools.py`                                | Writer fixtures, external readback and tool protocol gates                     |
| `docs/receipts/parquet-write-io-2026-12-19/`, `docs/receipts/tpch-suite-write-2026-12-19/` | Write grid/plan/comparison and refreshed suite receipts                        |

## Verification gates

- Local and remote `make verify test`: Parquet reader and writer fixtures pass.
- Remote Fil-C 0.686 `make test-filc` and `make test-asan`: write core exact and
  memory safe; lane tests unchanged.
- Remote `test-parquet-tools` (5 tests) covers pyarrow two-row-group read,
  writer roundtrip, external DuckDB readback, write grid and comparison
  receipts.
- Remote `test-suite-tools` (15 auto-plan tests incl. byte policy),
  `test-flow-tools`, `test-q6-tools`, `check-policy` pass; refreshed suite
  reports zero unresolved and matching digest; release builds, `make lint-docs`,
  code-lint, public-tree and CI gates pass.

## Decision log

| Observation                                                  | Decision                                                                                     |
| ------------------------------------------------------------ | -------------------------------------------------------------------------------------------- |
| Read slice needed the write half for real Parquet IO battles | Add pure-C V1 writer with exact external readback                                            |
| Per-bit packing prototype was CPU-bound at 1113 ms           | Group-accumulator bit packing and direct page buffers cut to about 400 ms at identical bytes |
| Uncompressed adaptive writes are faster but 25% larger       | Add byte_budget_percent IO policy so auto-plan rejects byte-inefficient candidates           |
| Snappy writer output needed external compatibility           | pyarrow metadata and DuckDB read_parquet exact Q6 readback verify the file                   |

## Remaining Unknowns

- Multi-page chunks, optional/nested columns, other codecs and fsync/direct-IO
  strategies remain future candidates.
- JIT-generated transcode kernels for write encoding remain future work; this
  slice uses scalar C with feature-driven orchestration.
- Unmodified SQL text parsing and complete 22-query coverage remain out of
  scope; completeness stays 4 of 22.
