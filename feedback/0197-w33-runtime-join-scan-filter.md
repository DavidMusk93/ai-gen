---
id: "0197"
title: "W33: runtime join-key bitmap prefilter pushed into chain raw scans"
status: done
priority: P0
area: [fullchain, scan, join, runtime-filter, bitmap, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Push a bounded join-key membership bitmap into selective chain raw scans so rejected probe rows skip payload decode while kept rows keep exact typed filters and joins."
compat: "Exact oracle, join output order, selections, lazy/raw and chain filter semantics stay unchanged; only I32 single-key inner and semi/anti chain joins with build rows 256+ and at least 4x probe skew inside a 16M key span are admitted; malformed rows are kept for exact typed validation."
---

# W33: runtime join-key bitmap prefilter pushed into chain raw scans

## Summary

- Selective single-key chain joins now build a dense 1-bit membership bitmap
  from the bounded materialized build/semi side key domain and attach it to the
  raw filtered scan for later tiles.
- Rejected probe rows skip payload decoding; kept rows reuse existing raw
  filtered slicing, width-grouped chain join probes and typed chain filters,
  preserving exact oracle semantics.
- Admission is generic: I32 single column keys, build rows at least 256, probe
  stream at least 4x build, key span at most 16M entries (at most 2 MB bitmap).
  The bitmap lives inside the existing raw scan arena and frees with it.
- First tiles stay on the typed path; later tiles use runtime bitmap filtering.
  Profiles record `scan_runtime_filter=1` while keeping `raw_predicate=0`;
  fullchain facts, regime `runtime_join_filter_routed` and candidate
  `scan_runtime_join_filter` cover the lever.
- Added policy boundary, raw bitmap slice and synthetic runtime-filter join
  fixtures, plus fullchain regime coverage.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified on every
  timed run; receipt under
  `docs/receipts/sf1-runtime-join-scan-filter-2026-12-29/paired-ab.json`:
  q4 SF1 execute `187.0 -> 127.8 ms` (paired `+29.62%`, total `+28.84%`),
  q4 SF2 `386.2 -> 275.7 ms` (`+28.02%`, total `+27.08%`), q8 SF2
  `433.0 -> 386.3 ms` (`+12.68%`, total `+8.91%`), q9 SF2
  `660.0 -> 614.7 ms` (`+4.96%`, total `+6.04%`).

## Geometry

```text
+------------------------------------------------------+
| layer: materialized bounded I32 build/semi keys      |
| min..max span <= 16M -> 1-bit bitmap <= 2 MB         |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: chain raw filtered scan                       |
| probe key slice -> bitmap membership test            |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: kept rows only                                |
| typed decode, chain filters and host join probes     |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------- | ----------------- | ------------------: | ------------: |
| q4    | sf1   | runtime bitmap | 187.0 -> 127.8 ms | +29.62%             | +28.84%       |
| q4    | sf2   | runtime bitmap | 386.2 -> 275.7 ms | +28.02%             | +27.08%       |
| q8    | sf2   | runtime bitmap | 433.0 -> 386.3 ms | +12.68%             | +8.91%        |
| q9    | sf2   | runtime bitmap | 660.0 -> 614.7 ms | +4.96%              | +6.04%        |

- Screen profile pass: q4 lineitem chain scan kept 229,614 of 6M rows (3.8%)
  and join4 fell to 1.7 ms; q8 lineitem scan kept 43,678 rows (0.7%); q9
  lineitem scan kept 319,292 rows (5.3%) with `scan_runtime_filter=1`.
- Fixtures cover policy boundaries, raw filter bitmap membership slices and
  synthetic chain runtime filter join exactness.

## Decision log

| Observation                                                                                                     | Decision                                                                                              |
| --------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| q4/q8/q9 chain scans decode payloads for millions of probe rows that cannot match the filtered small build side | Build bounded I32 membership bitmap and test raw probe key slices before typed payload decode         |
| Bitmap must not add long-lived heap ownership to chain error paths                                              | Allocate bitmap inside existing raw scan arena so all cleanup paths free it automatically             |
| First tile is read before raw mode sampling and is tiny compared with full scans                                | Keep first tile typed and enable runtime bitmap filtering for later raw filtered tiles                |
| Raw filtered tile stores compact slices; kept rows reuse lane_chain_raw_tile decode and exact chain filters     | Reuse existing raw_mode loop and chain join apply paths with no new join kernel                       |
| Single fixed-width I32 key with too large build or narrow skew has little filtering value                       | Gate by build 256+, probe >= 4x build, span <= 16M (bitmap <= 2 MB); other keys/shapes stay unchanged |

## Rejected during W33

- Dense direct-domain arrays for 12M orderkey domains: 48 MB heads plus 48 MB
  temporary counts would violate the low-memory goal; 1-bit runtime bitmap is at
  most 2 MB.
- Runtime filters for balanced or build-heavy joins: probe skew must be at least
  4x build so filtering likely pays for bitmap construction and checks.
- Changing first-tile typed path: first tile is only 2048 rows and changing raw
  setup order would expand fallback risk for negligible gain.
- Extending to I64/DEC2/string keys or outer joins: those shapes need separate
  exact parsing and null semantics and keep existing paths.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Only single-column I32 inner and semi/anti chain joins; build rows 256+,
  probe >= 4x build, span <= 16M; first tile stays typed; malformed keys keep
  rows for exact typed validation.
- Runtime bitmap rejects rows that definitely fail join membership; exact chain
  filters and join probes still run on kept rows.
- Next targets: scan delimiter/parse kernel work; runtime filters for I64/date
  keys or join chains with multi-key predicates need separate evidence.
