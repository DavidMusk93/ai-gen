---
id: "203"
title: "W40: lift 4 GiB raw slice ceiling with 40-bit packed offsets and 64-bit lazy offsets"
status: done
priority: P0
area: [raw, scan, scale, memory, sf100]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Raise the raw TSV slice offset ceiling from 4 GiB to 1 TiB using an 8-byte packed 40-bit offset / 24-bit length slice, keep compact lazy row offsets 64-bit, and update generated JIT slice load/store layout so SF100 lineitem/orders tables over 4 GiB execute with exact oracle."
compat: "Slice size stays 8 bytes and query answers are unchanged; files <=4 GiB remain supported, files up to 1 TiB are now mapped; field length is capped at 16 MiB and row offsets are 64-bit in compact lazy mode."
---

# W40: lift 4 GiB raw slice ceiling with 40-bit packed offsets and 64-bit lazy offsets

## Summary

- SF100 q17/q18 mirrors failed before execution with
  raw source: file exceeds slice range because raw slice offsets were uint32.
- Raw slices now pack 40-bit byte offset and 24-bit length into the same 8-byte
  cell (1 TiB file ceiling), compact lazy row offsets are uint64, and the JIT
  generated string slice load/store layout matches the packed representation.
- SF100 q17 (lineitem 13.8G) and q18 (lineitem 17.7G, orders 5.8G) now execute
  and verify exact oracle; SF1/SF2 all 44 mirrors remain exact.
- Changed-line coverage is 40/44 executable changed C lines (90.9%); slice
  pack/edge bounds and no-newline compact lazy row offsets are covered.

## Geometry

```text
+------------------------------------------------------+
| old 8-byte slice                                     |
| u32 offset (4 GiB ceiling) | u32 length              |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| packed 8-byte slice                                  |
| 40-bit offset (1 TiB) | 24-bit length (16 MiB)       |
| compact lazy row_offsets upgraded to u64             |
+------------------------------------------------------+
```

## Evidence

| 项目          | 数值                                                                                                              |
| ------------- | ----------------------------------------------------------------------------------------------------------------- |
| SF100 q17     | lineitem 600,037,902 rows / 13.8G; exact oracle true; execute 25.6-55.1s under shared host disk                   |
| SF100 q18     | lineitem 17.7G / orders 5.8G; exact oracle true; execute 115.2s                                                   |
| SF1/SF2 exact | 44/44 raw mirrors exact oracle with final binary 38c594afc7f2153295733300406cd42ac0a3156a3266271b0f96fd314a90ee25 |
| SF10 full     | 22/22 exact, total execute 40.61s (pre-packed-slice baseline recorded in scale report)                            |
| 性能检查      | SF1 CPU-time delta q1 about +3.7%, q6 about +2.6%, q17 neutral; accepted as tradeoff for 1 TiB raw support        |
| 覆盖率        | 40/44 executable changed C lines (90.9%)                                                                          |

## Decision log

| Observation                                              | Decision                                                               |
| -------------------------------------------------------- | ---------------------------------------------------------------------- |
| raw slice offset was uint32 and rejected >4 GiB files    | Pack 40-bit offset + 24-bit length in 8 bytes; max offset 1 TiB        |
| Compact lazy row offsets also stored uint32 file offsets | Upgrade row_offsets to uint64 with 64-bit storage                      |
| JIT string kernels assumed two u32 words                 | Update JIT load/store/group-key slice packing to 40/24 bit layout      |
| Bitfield writes caused measurable raw scan overhead      | Use packed slice make helper and optimized raw predicate unpack helper |

## Rejected during W40

- Changing slice to 64-bit offset + 32-bit length (16 bytes): doubles slice traffic; rejected.
- Windowed mmap base sliding: breaks output string base pointers across tiles.
- Keeping uint32 slices and splitting TSV files at 4 GiB: requires output string rebasing across segments.

## Verification gates

- make test, make test-lane, make test-filc, Python tests, lint-docs,
  check-public-tree, git diff --check.
- All 44 SF1/SF2 mirrors exact with final binary 38c594afc7f2153295733300406cd42ac0a3156a3266271b0f96fd314a90ee25.
- SF100 q17/q18 exact oracle verified (packed-slice scale check).
- code-lint, mr-lint, nmem-lint pass.

## Boundaries and next

- Raw file size ceiling: 1 TiB (40-bit offset); single field length 16 MiB (24-bit); compact lazy row offsets 64-bit.
- Next scale work: full SF100 suite per-query cleanup due ~390G mirror budget, finish q16 SF100 hang investigation, then DuckDB SF10/SF100 paired baselines.
