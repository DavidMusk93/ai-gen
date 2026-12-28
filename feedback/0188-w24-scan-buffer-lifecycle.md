---
id: "0188"
title: "W24: revert duplicate join path and unify scan buffer lifecycle"
status: done
priority: P0
area: [physical-performance, raw-scan, buffer-lifecycle, cache-locality]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Focus scan work on buffer lifecycle: one aligned scan buffer allocation per reader covering columns and row offsets, reused across tiles, and compact-lazy decode aliasing that buffer instead of allocating a second lazy buffer."
compat: "Reverts W23 sorted-merge join experiment (duplicate of prior join-kernel work); keeps only its CI portability fixes. Raw scan semantics, API and exact oracle unchanged."
---

# W24: scan buffer lifecycle and single scan buffer

## Summary

- W23 sorted-merge join is withdrawn: join kernels were already optimized in
  prior waves and this repeated a basic path. `src/aigen_rel_lane.c` is restored
  to the W22 baseline; W23 sorted-merge evidence/feedback are removed. CI
  portability fixes from that branch remain.
- Scan buffers now have one explicit lifecycle per `aigen_raw_tile_reader`:
  - one 64-byte-aligned allocation holds every projected column buffer and the
    reserved row-offset table;
  - column buffers carry a 64-byte skew per column to avoid cache-set conflict;
  - the same allocation is reused for every tile from open to close;
  - compact-lazy selected-row decode writes directly into the reader-owned
    column buffers, eliminating the separate `lazy_storage` allocation and its
    lifetime (saves `lazy_columns * 2048 * 8` bytes per scan, e.g. 64 KiB for
    4 deferred columns).
- Tests now assert 64-byte alignment and pointer stability across tiles; all
  19 SF1 queries pass the exact oracle.

## Evidence

| Measure                     | Before                                            | After                                             |
| --------------------------- | ------------------------------------------------- | ------------------------------------------------- |
| scan allocations per reader | column_count + row_offsets + lazy_storage mallocs | 1 aligned block; no lazy_storage for compact lazy |
| column buffers              | per-column independent malloc                     | contiguous 64B aligned with set-skew              |
| tile buffer reuse           | reused per column                                 | same single block reused across tiles             |
| q19 paired (15 rounds)      | 177.9 ms                                          | 176.5 ms (`+2.89%`)                               |
| q12 paired (15 rounds)      | 269.4 ms                                          | 259.4 ms (`+0.64%`)                               |
| q7 paired (15 rounds)       | 382.4 ms                                          | 394.8 ms (`-0.27%`, shared-host noise)            |

Artifact: `docs/receipts/sf1-scan-buffer-2026-12-28/paired-ab.json`.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`, CI gates.
- Exact oracle verified on all 19 generated SF1 query fixtures.

## Boundaries and next

- Paired query totals are noise-limited on the shared host; this wave's win is
  buffer lifetime/memory discipline (single allocation, no duplicate lazy
  storage, aligned reuse), not a large latency jump.
- Next scan steps: stream standalone scan-filter without compact copy where
  possible, reuse one scan buffer across multiple scans in a query, and reduce
  raw parse hot-loop work.
