---
id: "0136"
title: "Parquet writer scratch reuse and unbuffered page writes, with rejected reader/writer probes"
status: done
priority: P1
area: [parquet, write, io, reuse, methodology]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Cut Parquet writer time with reusable per-writer scratch buffers and direct unbuffered page writes while keeping byte-identical files, paired A/B evidence and rejecting slower Snappy/plan/typed-index variants"
compat: "Internal writer buffer lifetime only; Parquet write bytes remain bit-identical, read path unchanged, 22/22 suite coverage and 5% byte budget unchanged. Refreshes 46-scenario plus Parquet receipts at the new digest."
---

# Parquet writer scratch reuse and unbuffered page writes

## Summary

After 0135 completed 22/22 TPC-H coverage and auto-plan moved to
`optimize_or_measure`, this round explored the Parquet reader/writer
vertical slice directly.

The winning change is writer-side only: one per-writer scratch set reuses
dictionary index/unique buffers, raw dictionary/data page bodies, the Snappy
output buffer and the 128 KiB `uint16_t` hash table across all row

groups and columns; stdio buffering is disabled so page writes go directly
from those buffers without an extra 53/107 MB copy. Output files remain
bit-identical to the baseline writer.

Paired alternating A/B receipts at the same digest and quiet-verified core
show 4.54% faster writer time at both SF1 and SF2.

Several alternative optimization points were implemented and measured, then
reverted: Snappy word-match extension was slower, a 32-bit whole-page Snappy
window table with copy4 was slower, skip-value sweeps around 96

gave no >1% gain, typed narrow dictionary index staging was about 1% slower,
and a four-way unrolled Snappy plan runner was slower.

The read path therefore keeps the 0109 mapped feature decoders and
sequential 16-byte plan runner.

The refreshed suite keeps 46 scenarios, 22/22 complete queries, zero
unresolved, `general-tpch-sota` on the declared suite and
`next_action=optimize_or_measure` with zero measured above-margin

candidates.

Suite plan at digest
`eae6b446b9c68e2ef26fb24dec3f5dcaf953aea4d8881251ba9ceb62c962e8a7` keeps
`general-tpch-sota` (general_sota=true), 46 scenarios, 22 complete queries,

geomean 0.034421 (29.05x), 46 wins, worst 0.405289; next action
`optimize_or_measure` with zero measured above-margin candidates.

### Exploration 1 (accepted): reusable writer scratch buffers

- The previous writer allocated and freed large buffers for every row group
  and column: `unique`/`indices` staging, `dict_raw`/`data_raw` page bodies,
  a fresh compressed Snappy output allocation and a fresh 128 KiB hash table.
  At SF1 this churns roughly 170 MB of allocations/faults across 49 row groups;
  at SF2 roughly twice that.
- `parquet_write_scratch` now owns `unique`, `indices`, `dict_raw`, `data_raw`,
  the reusable Snappy output buffer and hash table once per top-level write.
  Each `write_chunk` resets buffer lengths, grows capacities monotonically and
  writes each page before reusing the buffer for the next page or column.
- The Snappy compressor writes into the reusable output buffer and table
  instead of allocating/freeing per page; the wire bytes are unchanged because
  fragment boundaries, hash probing and literal/copy tag emission are
  unchanged.

### Exploration 2 (accepted): unbuffered direct page writes

- The writer previously wrapped the output `FILE *` in a 1 MiB stdio buffer;
  every compressed page body was copied into the stdio buffer and then copied
  again by the kernel write path. With reusable scratch buffers the body is
  already contiguous, so `setvbuf(..., _IONBF, 0)` writes page headers and
  bodies directly to the file descriptor and removes the extra
  53 MB SF1 / 107 MB SF2 memcpy.
- Combined A/B on bit-identical outputs:
  - SF1: base 131.903 ms -> reuse 126.170 ms (1.0454x, 4.54% faster),
    identical 53,301,130 bytes and SHA-256.
  - SF2: base 270.936 ms -> reuse 259.176 ms (1.0454x, 4.54% faster),
    identical 106,565,198 bytes and SHA-256.
  Both runs used alternating paired visits on one quiet-verified core; binaries
  are built from parent vs candidate source with the same gcc `-O3` flags.

### Exploration 3 (rejected): Snappy match/probe and staging variants

- Snappy word-match extension (`8-byte XOR + ctz` match length) increased SF1
  write from ~125.1 ms to ~147.3 ms; price double streams match mostly on
  short runs where the extra word loads/ctz dominate. Reverted.
- A 32-bit whole-page hash table with no per-fragment clear and copy4 tags
  increased SF1 write to ~201.3 ms and changed bytes slightly; cache footprint
  and far-match handling outweighed removed memsets. Reverted.
- Skip-value sweep around 96: 72/80/88 gave 169-170 ms, 104/112 gave ~132 ms
  versus 96 at ~132 ms; no candidate beat 96 by the 1% margin. Kept skip 96.
- Typed narrow dictionary index staging (u8/u16 indices plus typed JIT pack
  kernels) was bit-identical but ~1% slower than u32 staging in paired A/B;
  reverted. The u32 pack path remains the default.
- Four-way unrolled `aigen_parquet_plan_run` was ~8% slower on SF1 read
  (28.76 vs 26.72 ms paired A/B), likely from generated code/branch layout;
  reverted and kept the sequential 16-byte overcopy runner.

### Exploration 4 (accepted): refreshed receipts

- All 46 TPC-H scenarios and the Parquet read/write/grid receipts are
  refreshed at the new digest. The write grid still carries
  `adaptive_mixed_turbo` under the 5% byte budget; the read fused path is
  unchanged; both comparison receipts are quiet-eligible and exact against
  DuckDB readback.
- Auto-plan keeps 22/22 complete coverage, `general-tpch-sota` on the declared
  suite, zero above-margin candidates and `next_action=optimize_or_measure`.

## Architecture / Flow

```text
graph: flat
[compact columns per row group]
                |
                v
[per-writer scratch: unique/indices, page bodies, Snappy output, hash table]
                |
                v
[encode page -> compress into scratch -> direct unbuffered page write]
                |
                v
[reuse scratch for next column/row group; bit-identical file bytes]
                |
  [word-match / window-table / skip / typed-index / unroll probes -> rejected]
```

## Code and receipt targets

| Target                                                                | Change                                                                                           |
| --------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------ |
| `src/aigen_parquet_write.c`                                           | `parquet_write_scratch` reuse, Snappy compress-into table/output reuse, unbuffered page writes   |
| `scripts/bench_parquet_write.py` / `scripts/compare_parquet_write.py` | Scope wording updated for direct unbuffered page writes from scratch buffers                     |
| `docs/receipts/parquet-writer-reuse-2026-12-22/`                      | Refreshed read/write/grid receipts plus paired A/B `ab-writer-sf1.json` and `ab-writer-sf2.json` |
| `docs/receipts/tpch-suite-writer-reuse-2026-12-22/`                   | Refreshed 46-scenario suite, manifest and model plan                                             |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 40/47 executable changed C lines (85.11%) in src/aigen_parquet_write.c via gcov over the Q6 writer SF1 kernel pass; Python guards pass (uncovered: 535, 542, 543, 886, 887, 895, 896 defensive error-return branches).
- Bit-identical writer output and SHA-256 in paired A/B at SF1/SF2; suite zero
  unresolved and source digest bound; Parquet receipts refreshed with exact
  DuckDB readback and quiet host.

## Decision log

| Observation                                                         | Decision                                                                           |
| ------------------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| 22/22 TPC-H coverage reached; auto-plan `optimize_or_measure`       | Explore Parquet reader/writer directly, keeping paired 1% evidence                 |
| Per-chunk large allocations and stdio copy dominate writer overhead | Reuse scratch buffers and write pages unbuffered directly from them                |
| Paired A/B is 4.54% faster at both scales with identical bytes      | Adopt writer change; keep read path and 5% byte budget untouched                   |
| Snappy word/window/skip, typed index staging and plan unroll lost   | Revert all; record measured negatives and keep sequential 16-byte read plan runner |

## Results

Suite at `eae6b446b9c68e2ef26fb24dec3f5dcaf953aea4d8881251ba9ceb62c962e8a7`:
46 scenarios, zero unresolved, 22 complete queries, geomean 0.034421
(29.05x), 46 wins, worst 0.405289, claim `general-tpch-sota`

(general_sota=true), next_action `optimize_or_measure`.

Parquet read receipts are 28.396/56.565 ms (ratios 0.234651/0.254562); write
compare receipts are 126.385/261.196 ms (ratios 0.283099/0.289184), both
quiet-eligible and exact against DuckDB readback.

Paired alternating A/B writer receipts at the same digest: 131.903->126.170
ms (1.0454x) SF1 and 270.936->259.176 ms (1.0454x) SF2, outputs
bit-identical with SHA-256

`19baa548c9622e155014203ad655861289d4f905e4d1846ee3bb773d7498878f`/`b7c4c37e8a2b9e3e8b6b75ec230dc022bd57a9e86493ccbdbdeb2bafe3397591`,
both host quiet-verified.

## Remaining Unknowns

- Reader remains plan-driven and sequential at ~28/57 ms SF1/SF2; selective
  price materialization, shorter copies and now runner unrolling lost, so the
  next read frontier is page-plan encoding/code generation rather than simple
  loop tweaks.
- Writer Snappy probing still dominates compression time; word-match, window
  table and skip sweeps did not beat the current skip-96 `uint16_t` table.
- The 1% margin only covers writer vertical slice; TPC-H query timings are
  unchanged within host-run noise and no query micro-optimization is promoted.
- Paired A/B receipts use gcc `-O3` baseline and candidate binaries because the
  zig toolchain is no longer present on the benchmark host; the standard
  release Parquet write receipt records the same candidate binary.
