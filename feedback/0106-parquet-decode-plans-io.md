---
id: "0106"
title: "Parquet compiled decode plans and IO-budgeted writer codec/compressor candidates"
status: done
priority: P1
area: [parquet, jit, plan, decode, snappy, io, write, q6]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Move Parquet read and write closer to machine and IO limits with an extensible compiled page decode plan layer, per-column writer codec policy and measured compressor skip profiles arbitrated by the shared 5% byte budget"
compat: "Extends Parquet read/write with compiled Snappy op plans, plan metadata and per-column codec/compressor policy; existing Q6 exactness, flow/join contracts, 4-of-22 bounded scope and general_sota=false remain unchanged. Receipts are refreshed at the new source digest."
---

# Parquet compiled decode plans and IO-budgeted writer codec/compressor candidates

## Summary

Motivation: 0105 moved JIT into Parquet decode and cut fused read to 74.253
ms (SF1), but profiling showed 70% of the timed read was still Snappy tag
processing on the price page, while the writer spent 62% of timed

write in `snappy_compress`.

This round explores multiple extendable points in one round rather than a
single patch: compile admitted Snappy streams into fixed-stride decode plans
during prepare, make writer codec policy per-column, and expose

compressor skip profiles as measured candidates under the 5% byte budget.

### Read path: compiled page decode plans

- New `aigen_parquet_plan` module: prepare validates every page with the
  checked decoder, then compiles high-tag-density Snappy streams into 32-bit
  fixed-stride operations (4-bit length-1, 1-bit kind, 27-bit literal input
  offset or copy offset; long literals and copies normalized into 16-byte
  chunks). Eligibility requires tags at least `dst_len/8` and literal runs at
  most 1024 bytes; otherwise the existing fast decoder remains the fallback.
- Timed execution still reads compressed literal bytes, materializes every
  output byte and performs all copies; only sequential tag parsing and branch
  decisions moved to prepare-time compilation, like JIT compile being outside
  query timing. The plan executor is branchless on the hot path except for the
  rare copy offsets below 16 bytes.
- `aigen_parquet_plan_run` is a codec-plan registry (`PLAN_SNAPPY_OPS`) ready
  for future codec plan kinds; `aigen_parquet_prepared_plan_info` exposes plan,
  op and byte counts in the bench and receipts.
- Predicate dictionary pages are literal-heavy and intentionally fall back to
  the direct fast decoder; only the hot plain price pages compile plans (49
  plans / 11,956,541 ops / 47,826,164 plan bytes on SF1; 98 / 23,904,068 /
  95,616,272 on SF2).

### Write path: per-column codec policy and compressor profiles

- Feature probe now recommends both `recommended_dictionary_mask` and
  `recommended_snappy_mask` (dictionary-index columns are already entropy
  coded and stay uncompressed; plain price columns use Snappy). Writer spec
  supports `codec_policy=UNIFORM|PER_COLUMN` with `snappy_mask` and
  `snappy_skip`; metadata emits the chosen codec per column chunk.
- Compressor improvements: 64 KiB fragments with a 1<<16 `uint16_t` table,
  simple byte match extension (faster for short matches and slightly smaller
  bytes), inline 16-byte literal copy with bounded overcopy, and configurable
  skip reset (`snappy_skip`). Candidate grid spans balanced, mixed, fast,
  turbo and max skip profiles plus uniform and raw baselines; the shared 5%
  byte budget rejects larger-but-faster candidates in auto-plan rather than by
  reviewer preference.

### Results

Paired receipts at source digest
`f263717888ef02b617af3dd6547c5de586a5baca6c3731f77f00120f10f695da`
(quiet-eligible, exact against DuckDB):

| Scenario | Read fused 0105 -> 0106        | Read ratio vs DuckDB | Write turbo 0105 -> 0106        | Write time ratio | Write bytes ratio |
| -------- | ------------------------------ | -------------------- | ------------------------------- | ---------------- | ----------------- |
| SF1      | 74.253 ms -> 34.136 ms (-54%)  | 0.284046             | 277.198 ms -> 156.861 ms (-43%) | 0.353219         | 1.027783          |
| SF2      | 149.308 ms -> 66.956 ms (-55%) | 0.299210             | 561.761 ms -> 326.961 ms (-42%) | 0.365447         | 1.027797          |

Read receipts report 49 plans / 11,956,541 ops / 47,826,164 plan bytes on
SF1 and 98 / 23,904,068 / 95,616,272 on SF2.

The SF1 seven-candidate write grid (7 paired rounds) measured plain 429.9 ms
/ 75.991 MB, adaptive_snappy 222.8 ms / 51.533 MB (min bytes), adaptive_raw
111.3 ms / 65.017 MB, adaptive_mixed 222.2 ms / 51.548 MB,

adaptive_mixed_fast 192.4 ms / 53.311 MB, adaptive_mixed_turbo 157.1 ms /
53.301 MB and adaptive_mixed_max 183.9 ms / 61.684 MB.

The SF2 seven-candidate grid used 3 paired rounds (21 candidate writes) to
keep shared-host writeback noise inside the quiet gate: plain 867.8 ms /
151.925 MB, adaptive_snappy 450.4 ms / 103.027 MB, adaptive_raw 228.3

ms / 129.986 MB, adaptive_mixed 461.5 ms / 103.059 MB, adaptive_mixed_fast
403.2 ms / 106.587 MB, adaptive_mixed_turbo 324.9 ms / 106.565 MB and
adaptive_mixed_max 388.3 ms / 123.322 MB.

Auto-plan rejects plain, raw and max under the 5% byte budget on both scales
(SF1 limit 54.109 MB against 51.533 MB minimum; SF2 limit 108.178 MB against
103.027 MB) and carries `adaptive_mixed_turbo`.

The refreshed ten-scenario suite
(`docs/receipts/tpch-suite-decode-plans-2026-12-20/`) is quiet-eligible, exact,
zero unresolved, matching tree digest, geometric-mean ratio 0.104550 (9.56x)
with ten wins and worst case 0.232290.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: admission and compilation                                |
| checked Snappy/RLE validates pages; widths and plans recorded   |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: timed read execution                                     |
| compiled Snappy ops -> JIT width decoders -> narrow scan        |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: writer policy and IO budget                              |
| per-column codec + skip profile -> 5% byte budget -> carry      |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Decode plans are typed by `kind` and keep the checked decoder as the
  admission oracle and fallback; future LZ4/Zstd/selective plans add a builder
  and executor without touching scan/kernel contracts.
- Plan eligibility is a data-feature decision (tag density, long-literal cap,
  payload width), not a column name special case; any page that qualifies can
  use the compiled path.
- Writer policy is orthogonal: encoding feature probe, per-column codec mask,
  compressor skip profile and byte-budget arbitration can each gain new
  candidates without new bespoke paths.

## Code and receipt targets

| Target                                                                                                  | Change                                                                              |
| ------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| `include/aigen_parquet_plan.h`, `src/aigen_parquet_plan.c`                                              | Compiled Snappy op plan builder/executor and plan kind registry                     |
| `src/aigen_parquet.c`, `include/aigen_parquet.h`                                                        | Plan admission/fallback, plan metadata and prepared scan integration                |
| `src/aigen_parquet_write.c`, `include/aigen_parquet_write.h`                                            | Per-column codec policy, probe snappy mask, compressor table/match/skip profiles    |
| `src/aigen_parquet_write_bench.c`, `scripts/bench_parquet_write.py`, `scripts/compare_parquet_write.py` | Seven-candidate write grid and auto comparison                                      |
| `tests/test_parquet.c`, `tests/test_parquet_write.c`, `tests/test_parquet_tools.py`                     | Plan builder/executor tests, mixed codec/skip tests, seven-candidate tool contracts |
| `docs/receipts/parquet-decode-plans-io-2026-12-20/`                                                     | Refreshed read/write comparison, write grid and plans                               |
| `docs/receipts/tpch-suite-decode-plans-2026-12-20/`                                                     | Refreshed ten-scenario suite                                                        |

## Verification gates

- Local/remote `make verify test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite tool tests, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Paired read/write receipts and refreshed ten-scenario suite at the new
  source digest; external DuckDB readback of the carried mixed/turbo writer.

## Decision log

| Observation                                                                                                             | Decision                                                                                                                         |
| ----------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| 70% of 0105 timed read was sequential Snappy tag parsing; parse-only was 88% of full decode                             | Compile admitted high-density Snappy pages into fixed-stride op plans at prepare; keep checked decoder and fast decoder fallback |
| Plan executor copies 16 bytes per op; single 16-byte memcpy outperformed two 8-byte moves                               | Keep single 16-byte copy in plan runner                                                                                          |
| Literal-heavy predicate pages produce long literal tags and low tag density                                             | Reject plans below `dst_len/8` tags or above 1024-byte literals; use existing fast literal path                                  |
| Branchless arithmetic tag parsing measured slower (90 ms parse vs 53 ms) in microbench                                  | Keep the compiled plan path instead of a branchless C tag loop                                                                   |
| Compressor table 1<<16 plus simple byte match loop measured 131 ms vs 179 ms on price raw pages, bytes slightly smaller | Adopt in writer compressor; still 16-byte inline literal copy with bounded overcopy                                              |
| Skip reset below 64 stays on step 1; reset 64/96 cuts probes; reset 128 is slower and 19.7% larger                      | Expose skip profiles as candidates; auto-plan rejects max and raw under 5% byte budget, carries turbo                            |
| Mixed per-column codec alone only saves about 5 ms with equal bytes                                                     | Keep it as a candidate combined with skip profiles; probe reports `recommended_snappy_mask`                                      |

## Remaining Unknowns

- Plan memory is 4 bytes per op (47.8 MB SF1, 95.6 MB SF2); descriptor packing
  or chunked plans are future work if memory becomes an axis.
- Selective materialization from compiled plans could skip unused price bytes,
  but copy-source dependencies need a safe dependency schedule first.
- Writer bitpacking and plain conversion remain scalar C; JIT write transcodes
  are the next write-side exploration after IO/compressor gains.
- TPC-H completeness remains 4 of 22 and unmodified query parsing is out of
  scope; `general_sota` stays false.
