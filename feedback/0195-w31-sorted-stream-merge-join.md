---
id: "0195"
title: "W31: ordered streaming merge joins for sorted unique build keys"
status: done
priority: P0
area: [fullchain, join, merge, chain, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Replace hash build and random probe arrays on ordered single-key inner joins with a single-pass merge cursor over strictly increasing unique build keys and non-decreasing probe streams in chain and normal execution."
compat: "Exact oracle, join output rows and order, selections, lazy/raw tiles, chain fusion and right output columns stay unchanged; unordered, duplicate-key, multi-key, string, outer, semi/anti and non-inner join shapes keep existing host or generated paths."
---

# W31: ordered streaming merge joins for sorted unique build keys

## Summary

- Single fixed-width inner joins now stream through a merge cursor when the
  materialized right build keys are strictly increasing and unique and the
  left probe keys stay non-decreasing. Tiled chain joins keep one cursor
  across decoded tiles and normal lane joins validate both materialized
  streams before merging.
- Matched rows copy directly through the existing width-grouped host copy
  lists with no hash slots, bucket clearing or dense probe arrays, preserving
  selections, lazy/raw tiles and right output columns.
- Build duplicates/unordered keys decline in prepare; an unsorted probe tile
  aborts mid-stream, releases the partial output and re-runs the existing lane
  path exactly. Profiles record `join_sorted_merge=1`, `buckets=0` and
  `join_host_probe=0`; fullchain facts/regime and advisor candidate cover the
  ordered streaming merge lever.
- Added synthetic only-build-sorted chain merge, mid-stream unsorted probe
  fallback and normal merge fixtures; adjusted the W30 direct fixture to remain
  unsorted on its right input so direct-domain coverage stays separate.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified on all
  timed runs; receipt under
  `docs/receipts/sf1-sorted-stream-merge-join-2026-12-29/paired-ab.json`:
  q5 SF2 execute `650.3 -> 619.2 ms` (paired `+12.98%`, total `+5.20%`),
  q10 SF2 `395.9 -> 340.3 ms` (`+16.71%`, total `+12.48%`), q7 SF2
  `861.8 -> 840.0 ms` (`+24.91%`, total `+2.83%`), q12 SF2
  `511.9 -> 502.7 ms` (`+4.65%`, total `+1.94%`), q3 SF2
  `639.2 -> 579.8 ms` (`+2.59%`, total `+8.94%`).

## Geometry

```text
+------------------------------------------------------+
| layer: right build table                             |
| strictly increasing unique keys -> stream cursor     |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: filtered/decoded probe tiles                  |
| non-decreasing keys, inline order check, 1 cursor    |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: grouped-width host copy                       |
| matched rows only, zero hash/probe scratch arrays    |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------- | ----------------- | ------------------: | ------------: |
| q3    | sf2   | sorted merge   | 639.2 -> 579.8 ms | +2.59%              | +8.94%        |
| q5    | sf2   | sorted merge   | 650.3 -> 619.2 ms | +12.98%             | +5.20%        |
| q7    | sf2   | sorted merge   | 861.8 -> 840.0 ms | +24.91%             | +2.83%        |
| q10   | sf2   | sorted merge   | 395.9 -> 340.3 ms | +16.71%             | +12.48%       |
| q12   | sf2   | sorted merge   | 511.9 -> 502.7 ms | +4.65%              | +1.94%        |

- Screen profile samples (one alternating old/new pass, core 31):
  q5 SF2 join11 `231.0 -> 62.9 ms` (`-72.8%`), q3 SF2 join7
  `69.0 -> 18.0 ms` (`-73.9%`), q7 SF2 join10 `265.0 -> 118.0 ms`
  (`-55.5%`), q12 SF2 join4 `33.9 -> 14.1 ms` (`-58.4%`), q10 SF2
  join6 `21.9 -> 7.0 ms` (`-68.0%`). Merge profiles report
  `join_sorted_merge=1`, `join_host_probe=0`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary;
  fixtures cover chain sorted merge, mid-stream unsorted fallback and normal
  lane merge.

## Decision log

| Observation                                                                                                        | Decision                                                                                             |
| ------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------- |
| 12M-span orderkey joins spend 69-265 ms hashing/probing ordered streams                                            | Stream merge over strictly increasing unique build keys with one cursor and inline probe order check |
| TPC-H orders, filtered orders and joined order streams stay sorted by orderkey while lineitem probes are sorted    | Route chain and normal inner joins to merge before direct-domain and hash admission                  |
| Duplicate build keys would need right-group ordering alignment with existing chains                                | Require strict build uniqueness; duplicates and decreases decline in prepare                         |
| Mid-stream probe disorder cannot silently continue after emitting rows                                             | Validate inline, abort status 0, release owned output/hash and fall back to existing lane path exact |
| Build sortedness scan is O(build rows) while direct 12M domain arrays would allocate 48 MB heads plus 48 MB counts | Use streaming cursor with zero domain scratch; keep bounded direct probes for small domains          |

## Rejected during W31

- Dense direct-domain arrays for 12M orderkey spans: 48 MB heads plus 48 MB
  temporary counts would pressure L2 and raise memory power, violating the
  hardware-friendly goal.
- Merge without strict build uniqueness: duplicate build keys require output
  ordering alignment with existing probe chains and reference digests.
- Full upfront probe sortedness scan in chain execution: doubles tile reads;
  inline validation plus exact fallback keeps one sequential pass on hot paths.
- Extending merge to outer, semi/anti, multi-key, string or expression keys:
  those shapes keep host/JIT kernels and are outside the sorted inner probe
  candidate.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Single fixed-width numeric/date column key inner joins only; build keys must
  be strictly increasing and unique; probe keys must be non-decreasing.
- Normal lane validates both streams upfront; chain validates first tile in
  prepare and checks each later tile inline, aborting to existing lane fallback
  on disorder.
- Next targets: scan delimiter/parse fusion remains dominant; swapped
  semi/anti ordered probes and multi-key sorted merges need separate evidence.
