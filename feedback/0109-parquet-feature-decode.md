---
id: "0109"
title: "Parquet mapped predicate decoders and feature-only JIT scan, with selective-materialization and Snappy-profile negatives"
status: done
priority: P1
area: [parquet, jit, decode, write, snappy, io, methodology, q6]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Fuse dictionary predicate masks into the generated RLE decoders and shrink the hot Q6 kernel to sequential feature bytes, while recording selective price materialization and compressor-profile negatives"
compat: "Extends the Parquet read lane with mapped decoder and feature-batch interfaces; checked decoder, narrow scan, eager path, exactness, 5% write byte budget, 4-of-22 bounded scope and general_sota=false remain unchanged. Receipts refreshed at the new digest."
---

# Parquet mapped predicate decoders and feature-only JIT scan, with selective-materialization and Snappy-profile negatives

## Summary

Motivation: after 0108 the fused read was 33.737 ms (SF1) / 67.292 ms (SF2),
with timed breakdown `pred_decode 1.6 ms`, `RLE decode 6.0 ms`,
`price plan 16.1 ms`, `narrow scan 8.15 ms`.

The narrow kernel reloaded three decoded index arrays and performed
dependent dictionary-mask lookups for every row, while the write turbo arm
was 122.668/251.075 ms with Snappy compression dominating the gap over

`adaptive_raw` (75.5 ms grid). This round opens several independent
exploration points:

- Read: move dictionary→predicate-feature mapping into the generated width
  decoders and generate a feature-only aggregate kernel over three sequential
  byte arrays; keep old index/narrow path and eager fallback.
- Read negative: selective price materialization via dependency closure
  (byte-bitset blocks, DFS closure, row-aligned closure) against the 15 ms
  sequential full price plan.
- Read negative: 8-byte short-op and exact-length plan runner variants versus
  the single 16-byte overcopy runner.
- Write negative: Snappy table reuse, generation stamping, smaller 1<<15
  table and sparse touched-slot clearing versus the 128 KiB sequential clear.

### Read path: mapped feature decoders

- `aigen_parquet_codegen` now emits `parquet_decode_c%u_w%u_map` for every
  admitted dictionary width in addition to the original decoder: the same
  validated RLE/bitpacked stream is decoded, but each dictionary index is
  mapped through a per-column `uint8_t` feature table before the byte store.
- Prepare builds feature maps without caching decompressed results: ship and
  quantity masks use `0xff/0`, discount encodes `0` for non-matching values
  and the discount weight for matching values (`disc_feature`), while the
  original masks/weights stay for the checked/narrow paths.
- New JIT `parquet_q6_scan_features` reads three sequential feature bytes per
  row, tests `ship & qty & disc_weight` for eligibility, and loads price only
  for matching rows; no per-row index-to-mask dependency chain remains.
- `aigen_parquet_scan_fused_features` keeps the existing checked decoder,
  full price plan materialization, width>16 fallback and old narrow API as
  admission oracle and fallback; bench selects the feature path for fused.

### Negative exploration points

- Selective price materialization: the compressed price plan has 11.95M ops
  (49 row groups SF1), 50% copy ops and average op length 4.0 bytes; copy
  dependencies chain up to 7380 ops deep. Byte-bitset block closure marked
  2.3M ops / 11.3 MB of 48.0 MB but cost ~117 ms; DFS exact closure pushed
  4.3M tasks in ~124 ms; row-level closure regressed to ~183 ms. All were
  reverted: sequential `aigen_parquet_plan_run` is 15.1 ms and wins.
- Plan runner widths: 8-byte short copies ~17.7 ms and exact-length copies
  ~17.8 ms versus 16-byte overcopy 15.2 ms on the real price plans; keep
  16-byte copy.
- Snappy profiles: reuse without clear 170-184 ms and generation stamping
  158-159 ms versus clear 132-137 ms (false probe collateral/cache footprint);
  1<<15 table 129.5 ms / +13.6 KB versus clear 128.2 ms; sparse touched-slot
  clear 170 ms versus clear 141 ms. Sequential 128 KiB clear stays; no write
  change merged.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: prepare admission                                        |
| checked Snappy/RLE validates pages and builds feature maps      |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: timed mapped decode and feature scan                     |
| JIT width decoders apply masks; feature bytes -> JIT aggregate  |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: paired evidence and rejections                           |
| exact receipts; full price plan; negatives kept in feedback     |
+-----------------------------------------------------------------+
```

## Extensibility notes

- Mapped decoders are width-specialized generated functions with an explicit
  dictionary→feature callback table; new predicates can add feature maps
  without adding per-row branches or touching Parquet framing.
- The feature batch is a narrow sequential schema (`ship/qty/disc_features`
  plus plain price); eager compact and original narrow scan remain untouched
  as oracle and fallback.
- Write compressor profiles were exercised behind the existing spec/candidate
  path and rejected by paired evidence; no default write behavior changed.

## Code and receipt targets

| Target                                                    | Change                                                        |
| --------------------------------------------------------- | ------------------------------------------------------------- |
| `include/aigen_parquet.h`, `include/aigen_parquet_lane.h` | Mapped decoder table and feature batch/kernel interfaces      |
| `src/aigen_parquet_codegen.c`, `src/aigen_parquet_lane.c` | Mapped RLE decoders, feature scan kernel and lookups          |
| `src/aigen_parquet.c`                                     | Feature maps, mapped prepare integration and feature scan API |
| `src/aigen_parquet_bench.c`                               | Fused path uses mapped feature scan                           |
| `tests/test_parquet_kernel.c`                             | Old narrow and new feature scan exactness coverage            |
| `docs/receipts/parquet-feature-decode-2026-12-20/`        | Refreshed read/write receipts and write grid                  |
| `docs/receipts/tpch-suite-feature-decode-2026-12-20/`     | Refreshed ten-scenario suite                                  |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Paired read/write receipts and refreshed ten-scenario suite at the new
  digest; exactness and bit-identical write checks unchanged.

## Decision log

| Observation                                                                                      | Decision                                                             |
| ------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------- |
| Narrow scan spent 8.15 ms reloading indices and dependent dictionary masks                       | Generate mapped width decoders and a feature-only scan kernel        |
| Mapped decoder applies mask during timed RLE decode; feature kernel reads 3 bytes/row            | Adopt; keep old narrow path and checked decoder as fallback/oracle   |
| Selective price materialization closure is random-access heavy (117-183 ms vs 15.1 ms full plan) | Revert all selective plan code; keep full sequential materialization |
| 8-byte/exact plan copies measured 17.7-17.8 ms vs 15.2 ms 16-byte overcopy                       | Keep 16-byte overcopy runner                                         |
| Snappy reuse/stamp/smaller/sparse clear variants all lost to 128 KiB sequential clear            | Keep clear profile; no write change                                  |
| Timed read exact and faster; write bytes/time unchanged except refresh digest                    | Ship read feature path and record negatives                          |

## Results

Paired quiet-eligible receipts at digest
`0ca978bf7260a10afba4c687b15029561d660a3340541859b0166cf9271a09f2`
(`docs/receipts/parquet-feature-decode-2026-12-20/`):

| Metric                                   | SF1                                | SF2                                  |
| ---------------------------------------- | ---------------------------------: | -----------------------------------: |
| Read fused mapped feature scan vs DuckDB | 28.331 vs 121.891 ms (0.232426)    | 56.770 vs 225.232 ms (0.252050)      |
| Read eager compact                       | 125.955 ms (4.446x fused)          | 251.319 ms (4.427x fused)            |
| Write turbo JIT vs DuckDB COPY           | 120.804 vs 438.397 ms (0.275559)   | 255.279 vs 899.968 ms (0.283653)     |
| Write bytes JIT / DuckDB                 | 53,301,130 / 51,860,307 (1.027783) | 106,565,198 / 103,683,163 (1.027797) |
| Grid turbo JIT vs scalar                 | 122.70 vs 136.55 ms                | 256.45 vs 283.19 ms                  |
| Grid adaptive raw / snappy               | 72.74 / 184.29 ms                  | 163.08 / 381.75 ms                   |

Mapped feature decode cuts fused read 16.0%/15.6% versus 0108 (33.737/67.292
ms) while keeping exact DuckDB answers and full price materialization; eager
remains 4.4x slower.

Refreshed write receipts stay exact at identical bytes; auto-plan still
rejects plain, raw and max under the 5% budget and carries
`adaptive_mixed_turbo`, with the grid JIT arm 10.1%/9.4% faster than scalar.

The refreshed ten-scenario suite
(`docs/receipts/tpch-suite-feature-decode-2026-12-20/`) has zero unresolved
items, matching tree digest, geomean ratio 0.109599 (9.12x), ten wins and

worst case 0.233791; suite variation is host-run noise.

## Remaining Unknowns

- Price plan execution remains sequential and near 15 ms; selective closure
  loses due copy dependency chains and random access.
- Snappy probing dominates write compression; table-clear tricks lost, so the
  next write frontier is match/probe structure rather than clear policy.
- TPC-H completeness remains 4 of 22 and unmodified query parsing is out of
  scope; `general_sota` stays false.
