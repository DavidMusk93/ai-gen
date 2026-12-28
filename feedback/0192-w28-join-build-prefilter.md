---
id: "0192"
title: "W28: probe-key build-side prefilter for skewed inner joins"
status: done
priority: P0
area: [fullchain, join, cache, build-prefilter, advisor-model]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Build a probe-key hash bitmap, compact skewed right build input rows before hash build, and shrink hash table footprint, build inserts and cache misses while preserving output order and exact semantics."
compat: "Applies only to normal lane inner joins with 1-2 fixed-width numeric column keys, build_rows >= 131072, probe_rows >= 64 and build_rows >= 2x probe_rows. Bitmap false positives only retain extra build rows, compaction preserves original logical row order and bases, skipped or shallow matches leave the normal path untouched, and profile JSON adds join_prefilter fields."
---

# W28: probe-key build-side prefilter for skewed inner joins

## Summary

- Added a probe-key prefilter to `lane_join` in `src/aigen_rel_lane.c`: for
  build-heavy inner joins with at least 2x skew, the lane hashes probe keys
  into a two-bit bitmap, scans right key columns, counts rows passing the
  bitmap, and compacts only surviving right rows into a dense temporary table
  before hash build.
- The pass supports one or two fixed-width numeric column keys (I32/DATE and
  64-bit integer/date types), preserves original right logical row order and
  output bases, and emits identity selection only for compacted FILTER inputs
  so existing generated build/probe kernels stay valid.
- The prefilter is gated by `aigen_rel_policy_join_prefilter_admit` and records
  `join_prefilter` plus `join_prefilter_saved_rows` in profiles; framework facts
  and regime `join_probe_prefilter_routed` expose it to the optimization loop.
- On SF2 profiles, build inputs shrink sharply: q9 join9 `1,600,000 -> 88,403`,
  join11 `3,000,000 -> 635,497`; q21 join12 `2,570,970 -> 461,737`, join13
  `1,461,315 -> 212,535`; q12 join4 `1,365,789 -> 76,881`; q8 join13
  `181,281 -> 5,508`; q17 join4 `400,000 -> 1,771`; q18 join6
  `300,000 -> 1,724`.

## Geometry

```text
+------------------------------------------------------+
| layer: probe-key bitmap from left join input         |
| two bits per hashed key, 1-2 numeric columns         |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: right build scan and count pass               |
| keep rows whose key passes bitmap; reject >75% skip  |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: compact build rows in original order          |
| smaller hash table + exact probe output order        |
+------------------------------------------------------+
```

## Evidence

Alternating paired runs, core 31, 11 rounds per scale, exact oracle verified
on all timed runs; receipt under
`docs/receipts/sf1-probe-key-join-prefilter-2026-12-28/paired-ab.json`:

| Query | Scale | Implementation      | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | ------------------- | ----------------- | ------------------: | ------------: |
| q9    | sf1   | probe-key prefilter | 431.6 -> 409.9 ms | +3.82%              | +5.19%        |
| q9    | sf2   | probe-key prefilter | 916.0 -> 826.0 ms | +11.02%             | +9.12%        |
| q21   | sf1   | probe-key prefilter | 368.6 -> 325.5 ms | +13.44%             | +10.64%       |
| q21   | sf2   | probe-key prefilter | 748.7 -> 665.9 ms | +13.55%             | +10.83%       |

Profile node deltas on SF2 (alternating 3-round medians, exact lane):
q9 join9 `157.4 -> 64.5 ms`, join11 `172.9 -> 108.3 ms`; q21 join12
`150.8 -> 95.9 ms`, join13 `73.1 -> 42.1 ms`.

q12 join4 `62.5 -> 33.2 ms`; q8 join13 `5.3 -> 2.8 ms`; q17 join4
`6.4 -> 2.5 ms`; q18 join6 `6.1 -> 3.1 ms`. q9/q21 paired windows also show
compile near-flat because the prefilter reuses existing kernels and adds no JIT
functions.

## Decision log

| Observation                                                                                                              | Decision                                                                             |
| ------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------ |
| Skewed build joins hash and scan a large right build while probe is much smaller                                         | Build a probe-key bitmap and compact build input before hash build                   |
| Naive build-side swap regressed q9 joins (`join9/join11`) because probing 3M right rows costs more random lookup traffic | Reject swap; keep normal probe order and only shrink build input                     |
| Generated kernels for FILTER build nodes read `build_sel` unconditionally                                                | Give dense compact rows an identity selection map only when the build node is FILTER |
| Bitmap false positives can add rows but never remove matches                                                             | Count/compact pass preserves order; exact hash join still verifies keys              |
| Small or shallow skewed joins waste bitmap scans                                                                         | Policy requires probe >= 64, build >= 131072 and build >= 2x probe                   |
| Skipped or low-reduction builds should not pay compaction copies                                                         | Require kept > 0 and at least 25% reduction before compacting                        |

## Rejected during W28

- Runtime/plan build-side swap was prototyped on q9/q21: q21 saved some join
  time but q9 node9/node11 regressed because scanning millions of probe rows
  with random hash lookups outweighed build savings; rejected.
- Probe-slot software prefetch in generated join kernels improved q7 dense
  join by about 20% but mixed on q9/q21 and increased generated compile work;
  left out of this wave to keep compile flat and scope bounded.
- Dense direct join domain admission remains rejected per W20 evidence.

## Verification gates

- `make test` (including new prefilter policy boundaries and skewed multi-key
  fixture), `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with prefilter enabled.
- `code-lint` 0 findings on changed C/Python files, `mr-lint` valid with
  changed-line coverage above 90%, `nmem-lint` valid, PR CI gates pass.

## Boundaries and next

- Inner joins only; numeric column keys up to two; string or computed key
  shapes, left/semi/anti joins, shallow skew, and compact builds below 25%
  reduction keep the existing path.
- Toolchain/profile schema: `join_prefilter` and `join_prefilter_saved_rows`
  are additive JSON fields; no query-name branches.
- Next profile loop can extend prefilter eligibility to string keys after a
  reversible bitmap encoding and measure cache tradeoffs on larger maps.
