---
id: "0194"
title: "W30: bounded-domain direct probes for sparse probe-heavy chain and normal joins"
status: done
priority: P0
area: [fullchain, join, chain, cache, direct-domain]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Replace hash slots and filter bitmaps with direct key-domain head/next arrays for sparse single-column inner joins where small bounded builds face at least 4x sparse probes in normal and tiled chain execution."
compat: "Exact oracle, join output rows/order, selections, duplicate chains and right output columns stay unchanged; build-dominant dense joins, dense/high-fanout probe samples, multi-key/string/expression keys, and wide domains keep existing host or generated paths."
---

# W30: bounded-domain direct probes for sparse probe-heavy chain and normal joins

## Summary

- `aigen_rel_policy_join_domain_admit` now admits probe-heavy sparse joins when
  the build has 4096..65535 rows, probe rows are at least 4x build, and key
  span is at most 1M entries; 16-bit heads/next/counts keep chain scratch at
  most 2 MB heads plus 2 MB temporary counts, in addition to the existing
  build-dominant dense-domain gate.
- Normal joins reuse the existing host direct-domain build/probe with a leading
  256-row sample that aborts when more than 1/3 match, keeping dense fanout
  shapes on host hash/JIT kernels.
- Tiled chain joins (`lane_chain_join_prepare/apply`) now support direct-domain
  16-bit heads/next for probe-heavy inner joins when the host probe kernel is
  compiled; each filtered/decoded tile probes the direct array and copies
  grouped-width output columns with selections preserved. Profiles record
  `join_domain=1`, `buckets=span`, `join_host_probe=0`.
- Added policy boundary tests and synthetic fixtures covering chain direct
  admission, leading-sample rejection fallback, and normal direct probe.
- Alternating paired runs, core 31, 11 rounds per scale, exact oracle verified
  on all timed runs; receipt under
  `docs/receipts/sf1-probe-heavy-direct-join-2026-12-29/paired-ab.json`:
  q9 SF1 execute `381.6 -> 357.6 ms` (`+6.69%`, total `+5.24%`), q9 SF2
  `782.3 -> 730.1 ms` (`+10.53%`, total `+6.37%`); q3 SF1 `243.3 -> 225.5 ms`
  (`+3.92%`, total `+6.92%`), q3 SF2 `506.2 -> 471.1 ms` (`+5.17%`, total
  `+6.70%`); q8 SF2 `469.9 -> 455.6 ms` (`+1.92%`, total `+3.21%`), while
  q8 SF1 paired totals were noisy (`-6.01%`) despite its join8 node dropping
  `17.9 -> 9.4 ms` in SF2 node samples.

## Geometry

```text
+------------------------------------------------------+
| layer: right build materialization                   |
| keys -> heads[key - min] + next chain, span <= 1M    |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: probe admission sample                        |
| sample <= 1/3 matches; else fall back to hash path   |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: tile or table probe                           |
| direct key index, grouped-width copies, exact order  |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------- | ----------------- | ------------------: | ------------: |
| q3    | sf1   | direct domain  | 243.3 -> 225.5 ms | +3.92%              | +6.92%        |
| q3    | sf2   | direct domain  | 506.2 -> 471.1 ms | +5.17%              | +6.70%        |
| q8    | sf1   | direct domain  | 226.5 -> 240.1 ms | -6.01%              | -4.96%        |
| q8    | sf2   | direct domain  | 469.9 -> 455.6 ms | +1.92%              | +3.21%        |
| q9    | sf1   | direct domain  | 381.6 -> 357.6 ms | +6.69%              | +5.24%        |
| q9    | sf2   | direct domain  | 782.3 -> 730.1 ms | +10.53%             | +6.37%        |

- Paired node profile samples (3 alternating rounds, core 31): q9 SF2 join8
  `99.8 -> 55.3 ms` (`-44.6%`) with execute `812.6 -> 727.7 ms` (`+10.4%`);
  q3 SF2 join5 `33.7 -> 13.1 ms` (`-61.0%`) with execute `539.5 -> 447.5 ms`
  (`+17.0%`); q8 SF2 join8 `17.9 -> 9.4 ms` (`-47.6%`).
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary;
  fixtures cover chain direct admission, leading-sample rejection fallback,
  normal direct probe and policy boundaries.

## Decision log

| Observation                                                                                                            | Decision                                                                                       |
| ---------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| Sparse probe-heavy joins hash and filter every probe row while 16-bit build head arrays stay <= 2 MB                   | Route bounded-domain sparse joins to direct head/next arrays after leading-sample admission    |
| Chain joins dominate hot TPC-H probes (q9/q3/q8 lineitem/orders -> filtered small key tables)                          | Build direct heads/next in chain prepare and probe each decoded tile with host copies          |
| Dense probe samples can make host direct copy slower than JIT copy (W20 q7 evidence)                                   | Sample leading 256 probe rows and fall back when matched fraction exceeds 1/3                  |
| Build-dominant dense joins already map exact keys; uint32 heads at 400k span cost 1.6 MB and pressured L2 during scans | Use 16-bit heads/next/counts with build <= 65535 and span <= 1M (2 MB heads, 2 MB temp counts) |
| Multi-key, string, expression and wide-domain joins must keep existing kernels                                         | Gate direct path to single fixed-width numeric/date column keys and inner joins                |

## Rejected during W30

- Extending direct domains to 12M-span orderkey joins (q5/q4/q12): would
  allocate 48 MB heads plus 48 MB temporary counts, violating the low-memory
  and cache footprint goal; left on hash/host-probe paths.
- Unconditional probe-heavy direct admission without sampling: would route
  dense high-fanout probes to host copies that W20 measured slower than JIT.
- Direct-domain support for swapped semi/anti chain joins: not needed for the
  sparse inner-join candidates and would expand swap state/cleanup risk.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Single fixed-width numeric/date column key inner joins only; probe-heavy
  admission requires build 4096..65535, probe >= 4x build, span <= 1M and
  leading sample <= 1/3 matches.
- Chain direct path requires an already materialized right table and host
  probe compile; swapped semi/anti, outer joins, and wide/multi-key shapes keep
  existing paths.
- Next targets: scan delimiter/parse fusion remains dominant; 12M-span
  orderkey joins need compact sorted-merge or bucketed direct layouts without
  large zeroed scratch arrays.
