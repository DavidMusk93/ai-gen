---
id: "0196"
title: "W32: ordered streaming merge for sorted semi and anti joins"
status: done
priority: P0
area: [fullchain, join, semi, anti, merge, chain, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Replace hash build and probe arrays on sorted semi/anti joins with a streaming membership cursor in both swapped tiled chain joins and normal lane joins."
compat: "Exact oracle, semi/anti row filtering and left column order stay unchanged; unordered or duplicate left build keys, unsorted probes, multi-key, inner/outer, and other shapes keep existing host or generated paths."
---

# W32: ordered streaming merge for sorted semi and anti joins

## Summary

- Ordered merge now extends from W31 inner joins to semi and anti joins.
  Swapped chain execution walks a strictly increasing unique left table with
  one cursor while streaming non-decreasing probe tiles into match flags;
  normal lane joins stream sorted membership directly and accept sorted
  duplicate right keys.
- Chain swap prepare validates left key strict uniqueness and the first probe
  tile order; apply checks each later tile inline and sets flags in place.
  Mid-stream disorder returns status 0, releases flags/hash/partial output and
  falls back to the existing lane path exactly.
- Matched rows reuse existing host grouped-width copy and finish paths with no
  hash slots, bucket clearing or probe scratch arrays; profiles record
  `join_sorted_merge=1`, `buckets=0` and `join_host_probe=0`.
- Added synthetic chain semi, chain anti, mid-stream unsorted fallback and
  normal semi/anti fixtures; existing unsorted swapped semi fixtures remain on
  the hash path.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified on every
  timed run; receipt under
  `docs/receipts/sf1-sorted-semi-anti-merge-2026-12-29/paired-ab.json`:
  q4 SF1 execute `195.7 -> 183.3 ms` (paired `+3.07%`, total `+5.11%`),
  q4 SF2 `429.6 -> 364.7 ms` (paired `+15.63%`, total `+14.48%`).
  One paired profile pass showed q4 join4 SF1 `22.5 -> 8.0 ms` and SF2
  `56.8 -> 16.5 ms`.
- Companion q20 paired runs were positive but its hot first join was already
  merged in W31 and its code path is unchanged; that drift is treated as
  shared-host noise, not a causal W32 claim.

## Geometry

```text
+------------------------------------------------------+
| layer: sorted unique left table (swap build side)    |
| key cursor advances only past probe keys             |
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
| layer: match flags and left-only output              |
| semi keeps matched, anti keeps unmatched, exact      |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------- | ----------------- | ------------------: | ------------: |
| q4    | sf1   | sorted merge   | 195.7 -> 183.3 ms | +3.07%              | +5.11%        |
| q4    | sf2   | sorted merge   | 429.6 -> 364.7 ms | +15.63%             | +14.48%       |

- One alternating profile pass, core 31: q4 SF1 join4 `22.5 -> 8.0 ms`
  (`-64.4%`), q4 SF2 join4 `56.8 -> 16.5 ms` (`-71.0%`); profiles report
  `join_sorted_merge=1` and `join_host_probe=0`.
- Fixtures cover chain semi, chain anti, mid-stream unsorted fallback and normal
  semi/anti sorted merge, all compared against the reference oracle.

## Decision log

| Observation                                                                                  | Decision                                                                                          |
| -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| q4 probes 3.8M-7.6M sorted lineitem keys against 53k-106k sorted unique filtered orders keys | Walk a left-table cursor across non-decreasing probe tiles and set match flags without hash build |
| Left build keys are strictly increasing unique while probes contain duplicate orderkeys      | Require strict unique left keys in swap merge; allow duplicate, non-decreasing probe keys         |
| Normal semi/anti membership only needs existence, not right uniqueness                       | Allow non-decreasing duplicate right keys in normal lane sorted membership merge                  |
| Mid-stream probe disorder cannot continue after partial flags are set                        | Return status 0, release flags, hash and owned output, then re-run existing lane fallback exactly |
| Hash build of 3.8M-7.6M rows costs 22-57 ms; sequential cursor touches build and probe once  | Prefer streaming membership cursor before hash on eligible sorted semi/anti joins                 |

## Rejected during W32

- Dense direct arrays for 12M orderkey domains: 48 MB heads plus 48 MB
  temporary counts would pressure L2 and raise memory power.
- Requiring strict unique right keys for normal semi/anti merge: membership only
  needs sorted non-decreasing right keys; duplicates are skipped by the cursor.
- Keeping hash build for swapped semi/anti: sequential flags replace random
  slots and avoid the large build hash allocation.
- Extending merge to left/outer joins or multi-key membership: those shapes need
  null-extension and tuple comparison semantics outside this candidate.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Single fixed-width numeric/date column key semi/anti joins only; chain swap
  requires strictly increasing unique left keys and non-decreasing probe keys;
  normal lane allows non-decreasing right duplicates.
- Unordered keys, swapped unsorted shapes, multi-key joins, left/outer joins and
  inner merge keep their existing paths unchanged.
- Next targets: continue scan delimiter/parse work; ordered outer joins or
  multi-key merges need separate semantics and paired evidence.
