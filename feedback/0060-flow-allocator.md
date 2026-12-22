---
id: "0060"
title: "Measured flow input allocators: hugepage default, mmap startup trade and rejected buddy arena"
status: done
priority: P1
area: [runtime, perf, tools, formal]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Measure allocator candidates per query and scale; keep a measured best practice instead of an assumed universal allocator"
compat: "flow strategies and result semantics unchanged; explicit allocator modes are selectable"
---

# Measured flow input allocators

## Summary

The flow loader previously used one aligned allocation strategy and then a
read-only mmap staging copy into a 2MiB-aligned hugepage arena. The single
allocator choice was not measured against alternatives.

Six input allocator modes are now selectable: `fread64`, `mmap_ro`,
`staging64`, `fread_huge`, `staging_huge` and a jparser-style `buddy` arena.

Each mode validates the same AIGFLOW1 header, offsets, exact file size,
domains and ranges, and returns the same exact result.

Twenty-one alternating paired rounds on Q1 and Q6 at SF1 and SF2 on the
quiet physical host show no universal winner.

`mmap_ro` wins load, startup and load-plus-query end-to-end by 24-26% over
the default hugepage copy, while `fread_huge` keeps the query path fast: Q6
is 4.5-5.6% faster than non-hugepage allocations and 33-39% faster

than `mmap_ro`; Q1 query differences between hugepage variants are below the
predeclared 1% margin.

The jparser-style buddy arena is rejected for this single large contiguous
input: its 64-byte leaf metadata and lack of hugepage backing make load
slower than `fread_huge` and `mmap_ro` and raise peak RSS without

winning any metric. The default loader is `fread_huge`; `mmap_ro` remains an
explicit startup-oriented mode.

## Architecture / Flow

```text
graph: flat
[immutable AIGFLOW1 file: header, offsets, size, domains, ranges]
                                  |
   [fread copy: aligned or hugepage] -> [mmap staging copy]
                                  |
              [read-only mmap zero copy: startup win, query TLB trade]
                                  |
   [single-arena buddy: power-of-two leaves, generation lease]
                                  |
       [21 paired rounds -> auto-plan per metric -> measured default]
```

All modes produce the same `aigen_flow_data` columns, result sums and strict
means.

The loader closes the selected ownership path: `free` for libc modes,
`munmap` for `mmap_ro`, and release-then-destroy for the buddy lease.

The buddy module uses one power-of-two arena, free lists stored in released
blocks, one tag and generation per 64-byte leaf, split remainders,
equal-order buddy coalescing and generation-checked leases.

## Code targets

| Boundary         | Files                                                                                                                           |
| ---------------- | ------------------------------------------------------------------------------------------------------------------------------- |
| loader and modes | `include/aigen_flow.h`, `src/aigen_flow_data.c`                                                                                 |
| buddy allocator  | `include/aigen_flow_alloc.h`, `src/aigen_flow_alloc.c`                                                                          |
| measurement/CLI  | `src/aigen_flow_bench.c`, `scripts/flow_protocol.py`, `scripts/bench_flow_alloc.py`                                             |
| decision         | `scripts/auto_plan.py`                                                                                                          |
| regressions      | `tests/test_flow.c`, `tests/test_flow_alloc.c`, `tests/test_auto_plan.py`                                                       |
| finite model     | `docs/models/flow-alloc/Buddy.tla`, `scope.json`, `*.cfg`, `README.md`                                                          |
| receipts         | `docs/receipts/flow-alloc-2026-12-18/`, `docs/receipts/flow-final-2026-12-18/`, `docs/receipts/formal-flow-alloc-*-2026-12-18/` |

## Verification gates

All four allocator grids are quiet-host verified and every one of the 24
candidates per grid is exact and eligible. All six allocators agree on the
result sums and means before timing.

`auto_plan.py` resolves load, startup and end-to-end for `mmap_ro` at all
four scenarios; Q6 SF2 resolves `fread_huge` for query by 1.22%, while Q1
SF1/SF2 and Q6 SF1 query are unresolved below the 1% margin between

the two hugepage variants (`fread_huge` is faster on all three, but the
margin does not establish a winner).

The final default-loader flow grids (`direct,packed,vector`, 21 rounds)
still carry `vector` for Q1/Q6 at both scales; the quiet Q1 SF2 r2 grid is
used while the earlier unquiet grid is retained.

Eleven paired DuckDB 2.0.1 comparisons are silent-host and timing-stable
eligible with `aigen/DuckDB` ratios 0.027229/0.027231 for Q1 SF1/SF2 and
0.116792/0.121970 for Q6 SF1/SF2.

The finite buddy model checks 611 generated states, 428 distinct states and
0 pending states.

`Buddy-stale-mutation.cfg` violates `NoStaleRelease` (118 generated states);
`Buddy-drop-remainder-mutation.cfg` violates `ExactPartition` (2 states);
the unmutated config is rerun afterward and passes again.

C unit tests cover split/merge reuse, nonadjacent fragmentation, stale lease
rejection, busy destroy, 64-byte alignment and 4,000 deterministic mixed
lifetimes.

Existing pure-C, Fil-C, ASAN/UBSAN, Zig release, flow-tool and policy gates
pass.

## Decision log

1. **No universal allocator assumption.** The first candidate was the
   jparser-style buddy pool, not because buddy is assumed best but because its
   ownership/generation design is reusable. The six-mode grid measures load,
   startup, query and load-plus-query end-to-end independently. `auto_plan.py`
   owns every metric decision; the implementation does not select a winner by
   inspection.

2. **Buddy rejected for this workload.** A 63MB SF1 file rounds to a 64MiB
   buddy arena with one 64-bit generation and one tag per 64-byte leaf, adding
   about 9MiB metadata (18MiB at SF2). It has no hugepage backing and its load
   is 87.45/173.42ms versus `mmap_ro` 54.00/106.79ms and `fread_huge`
   68.98/137.05ms. Its Q6 query is 2.764/5.780ms, slower than hugepage
   `fread_huge` 2.591/5.475ms; peak RSS is 135.9/207.8MiB versus 126.5/189.5MiB.
   The buddy design fits many lifetime-scoped small allocations; a flow input
   is one large immutable contiguous allocation, so its free-list and split
   machinery has no reuse opportunity to pay back its metadata. It stays
   selectable and unit-tested as a rejected candidate rather than being
   deleted.

3. **`mmap_ro` is a startup winner with a query trade.** Direct read-only mmap
   is zero-copy and wins load (54.00/106.79ms), startup (361.56/671.64ms Q1,
   213.03/404.85ms Q6) and load-plus-query end-to-end (60.97/120.72ms Q1,
   57.59/114.43ms Q6). File-backed pages on this ext4 5.15 host remain 4KiB;
   `madvise(MADV_HUGEPAGE)` reports zero file hugepages, so Q6 query is
   3.598/7.545ms versus `fread_huge` 2.591/5.475ms, and Q1 query is
   6.966/13.935ms versus 6.754/13.466ms. `mmap_ro` also requires an immutable
   file contract to avoid truncation SIGBUS and must retain its mapping until
   close. It is exposed as an explicit mode, not the default.

4. **Default `fread_huge`, staging rejected.** `staging64` and `staging_huge`
   map a second view before copying; staging raises peak RSS from 126.7/189.5MiB
   to 173.5/299.7MiB and load is slightly slower than `fread_huge`. Comparing
   hugepage variants, `fread_huge` has lower load and lower peak RSS and is
   faster on all query medians, though Q1 and Q6 SF1 query remain unresolved at
   the 1% margin; Q6 SF2 resolves `fread_huge` by 1.22%. `fread_huge` is the
   measured best default for query plus startup without mmap lifetime risk.

5. **Mmap pitfalls made explicit.** The read-only mapping is checked for regular
   file, size at least 128 bytes, exact canonical offsets, zero reserved bytes,
   domain bounds and exact file size before use; `aigen_flow_close` unmaps
   exactly once. Staging maps are unmapped immediately after copy. The default
   `fread_huge` path avoids mmap entirely, while `mmap_ro` retains the documented
   immutable-file boundary for callers who choose the startup win.

| Median load ms | Q1 SF1 | Q1 SF2  | Q6 SF1 | Q6 SF2  |
| -------------- | ------ | ------- | ------ | ------- |
| fread64        | 83.063 | 164.975 | 82.987 | 164.907 |
| mmap_ro        | 53.997 | 106.790 | 54.033 | 106.866 |
| staging64      | 87.199 | 173.680 | 87.072 | 173.753 |
| fread_huge     | 68.982 | 137.047 | 68.832 | 137.106 |
| staging_huge   | 70.398 | 140.559 | 70.324 | 140.761 |
| buddy          | 87.450 | 173.420 | 87.284 | 173.367 |

| Median query ms | Q1 SF1 | Q1 SF2 | Q6 SF1 | Q6 SF2 |
| --------------- | ------ | ------ | ------ | ------ |
| fread64         | 6.807  | 13.514 | 2.714  | 5.750  |
| mmap_ro         | 6.966  | 13.935 | 3.598  | 7.545  |
| staging64       | 6.810  | 13.528 | 2.751  | 5.789  |
| fread_huge      | 6.754  | 13.466 | 2.591  | 5.475  |
| staging_huge    | 6.779  | 13.475 | 2.612  | 5.542  |
| buddy           | 6.805  | 13.522 | 2.764  | 5.780  |

| Peak RSS MiB | Q1/Q6 SF1 | Q1/Q6 SF2 |
| ------------ | --------- | --------- |
| fread64      | 126.8     | 189.6     |
| mmap_ro      | 126.7     | 189.6     |
| staging64    | 173.5     | 299.5     |
| fread_huge   | 126.7     | 189.6     |
| staging_huge | 173.5     | 299.6     |
| buddy        | 135.9     | 207.8     |
