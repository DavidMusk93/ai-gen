---
id: "0107"
title: "Parquet write JIT encode lane and generated-IR methodology: width-specialized bitpack, plain conversion and rejected micro-variants"
status: done
priority: P1
area: [parquet, jit, write, encode, bitpack, snappy, io, methodology, q6]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Close the writer's scalar encoding gap with a native JIT write lane (width-specialized bitpack and plain conversion), keep an abstract encoder interface with C fallback, and record generated-IR, plan-runner and dictionary-map experiments as reproducible evidence"
compat: "Adds a JIT write lane and encoder interface to Parquet write; scalar C fallback keeps C/Fil-C tests unchanged. Existing read/write exactness, IO byte budget, 4-of-22 bounded scope and general_sota=false are unchanged; receipts are refreshed at the new source digest."
---

# Parquet write JIT encode lane and generated-IR methodology

## Summary

Motivation: 0106 brought fused read to 34.136 ms with compiled decode plans,
but the writer was still scalar C.

Profiling timed turbo write showed `encode_dict_body` around 15%,
`encode_plain_body` around 5%, literal emission about 7% and
`snappy_compress` around 25-32%; `write_q6` also included dictionary-map

scans and buffered IO.

This round adds a native JIT write lane symmetric to the read lane while
keeping the writer API abstract and falling back to scalar C for every
codec/encoding, then records several micro-variants as measured decisions

rather than assumptions.

### Write JIT encode lane

- `aigen_parquet_write.h` now exposes an optional pure-C encoder interface
  (`aigen_parquet_write_encoders`: `pack[1..32]`, `plain_d1`, `plain_d100`)
  and `aigen_parquet_write_q6_encoders`; `aigen_parquet_write_q6` passes NULL
  and remains the scalar fallback for tests/Fil-C.
- `aigen_parquet_write_codegen`/`aigen_parquet_write_lane` generate
  width-specialized `parquet_pack_wN` functions for widths 1..32 and plain
  conversion functions `parquet_plain_d1`/`parquet_plain_d100`, then load them
  through jitkit with a native host target. Packing uses constant shifts,
  masks and byte stores per 8-value group; plain conversion uses `uitofp` and
  IEEE `fdiv` to remain byte-identical with scalar division.
- The writer allocates 8 zero-padded dictionary index slots so the generated
  pack loop needs no tail branch; dictionary page headers/bodies and the
  resulting Parquet bytes are bit-identical between scalar and JIT paths.
- The writer bench supports a scalar comparison strategy
  `adaptive_mixed_turbo_scalar`; all other strategies use the native lane when
  built, record compile/object/target identity and report JIT pack/plain chunk
  counts. The eight-candidate grid lets auto-plan choose scalar vs JIT using
  paired receipts and the 5% byte budget.

### Results

Paired receipts at source digest
`063e234755217efd60b073b53b83847498036371ed822b6ecf0aea9c0bf786c0`
(quiet-eligible, exact, JIT/scalar files bit-identical):

| Scenario | Write JIT turbo 0106 -> 0107      | Scalar -> JIT in 0107 grid   | JIT turbo / DuckDB time | Bytes ratio vs DuckDB |
| -------- | --------------------------------- | ---------------------------- | ----------------------- | --------------------- |
| SF1      | 156.861 ms -> 142.951 ms (-8.9%)  | 158.15 -> 144.06 ms (-8.9%)  | 0.319106                | 1.027783              |
| SF2      | 326.961 ms -> 293.828 ms (-10.1%) | 324.38 -> 288.55 ms (-11.0%) | 0.325618                | 1.027797              |

Read receipts refreshed at the same digest: SF1 33.487 ms (0.276820 of
DuckDB), SF2 66.788 ms (0.302427).

Write grid details: SF1 plain 425.61 ms / 75.991 MB, adaptive_snappy 207.24
/ 51.533 MB (min bytes), adaptive_raw 93.80 / 65.017 MB, adaptive_mixed
201.19 / 51.548 MB, mixed_fast 176.53 / 53.311 MB, mixed_turbo 144.06

/ 53.301 MB, mixed_max 171.88 / 61.684 MB, mixed_turbo_scalar 158.15 /
53.301 MB; SF2 plain 857.65 / 151.925 MB, adaptive_snappy 422.50 / 103.027
MB, adaptive_raw 199.17 / 129.986 MB, adaptive_mixed 408.84 / 103.059

MB, mixed_fast 364.27 / 106.587 MB, mixed_turbo 288.55 / 106.565 MB,
mixed_max 349.91 / 123.322 MB, mixed_turbo_scalar 324.38 / 106.565 MB.

Both grids used 3 paired rounds (24 candidate writes per scale) to keep
shared-host writeback inside the whole-host 95% quiet gate; auto-plan
rejects plain, raw and max on byte budget and carries

`adaptive_mixed_turbo`.

The refreshed suite (`docs/receipts/tpch-suite-write-jit-2026-12-20/`) is
quiet-eligible, exact, zero unresolved, matching tree digest, geometric-mean
ratio 0.108256 (9.24x) with ten wins and worst case 0.234007.

Microbenchmark after pointer-induction codegen: `pack12` 0.054 ms vs scalar
0.091 ms per 131,072-row chunk (1.7x faster) with bit-identical output.

Naive JIT pack with per-lane address arithmetic was slower (0.141 ms vs
0.091 ms).

Plan-runner unroll-2 was slower on SF1 read (38.4 ms vs 33.5 ms) and
reverted; two-pass range dictionary map did not improve scalar write
(162-166 ms vs 157-160 ms) and was reverted.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: admission and measured motivation                        |
| profile writer phases; record byte/CPU hypotheses               |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: encoder interface and native JIT write lane              |
| scalar C fallback; width-specialized pack + plain IR            |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: paired evidence and IO budget                            |
| bit-identical files; scalar vs JIT grid; 5% byte budget carry   |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Encoder interface is pure C and decoupled from jitkit; future codecs/kernels
  can supply new function pointers or lanes without touching Parquet framing.
- Generated pack functions cover all widths 1..32 and independent codegen
  helpers make new plain conversions additive; scalar paths stay available as
  oracle/fallback and for Fil-C.
- The workflow generalizes to other encode/decode kernels: profile first,
  generate IR, compare generated versus scalar/previous arms by paired
  receipts, keep only measured wins, and retain rejected variants with numbers.

## Code and receipt targets

| Target                                                                       | Change                                                                    |
| ---------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| `include/aigen_parquet_write.h`                                              | Pure-C encoder interface, stats counters and `write_q6_encoders`          |
| `include/aigen_parquet_write_codegen.h`, `src/aigen_parquet_write_codegen.c` | Width-specialized pack IR and plain conversion IR                         |
| `include/aigen_parquet_write_lane.h`, `src/aigen_parquet_write_lane.c`       | jitkit lane prepare/lookup/release and target/ledger evidence             |
| `src/aigen_parquet_write.c`, `src/aigen_parquet_write_bench.c`               | JIT dispatch, padded indices, scalar fallback and scalar-vs-JIT strategy  |
| `tests/test_parquet_write_kernel.c`                                          | Bit-identical scalar/JIT files across widths 12/6/4, tail and plain paths |
| `docs/receipts/parquet-write-jit-lane-2026-12-20/`                           | Refreshed write grid/plan/compare and read compare                        |
| `docs/receipts/tpch-suite-write-jit-2026-12-20/`                             | Refreshed ten-scenario suite                                              |

## Verification gates

- Local/remote `make test`, `make test-lane` (including new write kernel
  test), `make test-asan`, `make test-filc`, flow/parquet/suite/q6 tools,
  `check-policy`, `make lint-docs`, `scripts/check-public-tree.py`, code-lint
  and mr-lint.
- Paired read/write receipts, eight-candidate write grid and refreshed suite
  at the new digest; external DuckDB readback of the carried JIT writer.

## Decision log

| Observation                                                                                | Decision                                                                                                                   |
| ------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------- |
| Writer profile showed scalar encode and dictionary scans as real remaining cost            | Add native JIT write lane behind a pure-C encoder interface with scalar fallback                                           |
| Naive generated pack with per-lane GEP/multiply was slower than scalar (0.141 vs 0.091 ms) | Rewrite codegen with pointer induction (`idxp += 32`, `dstp += width`) and constant byte offsets; retest 0.054 vs 0.091 ms |
| JIT plain conversion uses IEEE fdiv; scalar writer also divides                            | Compare full Parquet files byte-for-byte in kernel test; keep exact rounding and identical bytes                           |
| Scalar and JIT turbo files have identical bytes                                            | Expose scalar comparison strategy in grid; auto-plan arbitrates speed under the same 5% byte budget                        |
| Plan runner unroll-2 measured 38.4 ms vs 33.5 ms on SF1 read                               | Revert unroll-2; record negative result                                                                                    |
| Two-pass range dictionary map did not beat full-domain map                                 | Revert range map; keep simple direct-domain map                                                                            |
| Compiler outlined literal emission in write profile                                        | Force-inline bounded literal copy/emission helpers in compressor; verify exactness and receipt time                        |

## Remaining Unknowns

- JIT plain conversion does not yet vectorize `uint32 -> double / 100`; a
  vector IR variant or exact reciprocal scheme is a future candidate.
- Dictionary-map construction and Snappy hash probing remain scalar C; their
  best target may be cache/layout tuning or multi-page ILP rather than JIT.
- Read plans still materialize all price bytes; selective materialization has
  an estimated 8.6x dependency closure and needs a cheaper dependency index.
- TPC-H completeness remains 4 of 22 and unmodified query parsing is out of
  scope; `general_sota` stays false.
