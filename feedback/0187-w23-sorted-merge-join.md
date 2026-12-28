---
id: "0187"
title: "W23: sorted merge join for ordered fixed-width inner joins"
status: done
priority: P0
area: [physical-performance, join, cache-locality, memory-power]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Replace random-access hash probing with a linear sorted-merge join when both fixed-width single keys are ordered and build keys are unique, cutting probe memory traffic and cache pressure."
compat: "Inner join row order and exact oracle semantics preserved; fallback to hash/direct when probe is unordered, build has duplicates, or rows are small. SF1 local paired evidence only; official SF2 receipt refresh pending raw SF2 fixture."
---

# W23: sorted merge join

## Summary

- TPC-H lineitem/orders and filtered dimension joins expose naturally ordered
  fixed-width keys; the full-chain lane previously always used hash/direct
  joins. This wave adds a **host sorted merge join** for inner joins when:
  probe keys non-decreasing, build keys strictly increasing (unique), fixed
  width single key, rows >= 32768; otherwise it falls back to hash/direct.
- Output preserves probe row order and exact semantics; every one of the 19
  SF1 queries passed the exact oracle.
- 21-round paired SF1 evidence: q7 `+15.76%` (join8 `102.5 -> 44.0 ms`,
  hash buckets `2,097,152 -> 0`), q9 `+7.81%` (join11 `61.7 -> 13.1 ms`),
  q12 `+5.95%` (join4 `25.4 -> 5.1 ms`); weighted execute benefit on these
  three queries `8.75%`.
- This is a hardware-friendly shape: linear sequential reads, no large hash
  table, lower cache/memory traffic; it is not a declared terminal state.

## Changes

| File                                                            | Change                                                                                                                                                                                      |
| --------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `src/aigen_rel_lane.c`                                          | Add sorted-order key checks, merge apply preserving probe order, attempt before direct/hash join; avoid chain fusion for large scan-build inner joins so merge eligibility can be evaluated |
| `docs/receipts/sf1-sorted-merge-join-2026-12-28/paired-ab.json` | Paired SF1 evidence + profile node timings                                                                                                                                                  |
| tests                                                           | Existing relation/raw tests plus exact oracle run on all 19 generated SF1 queries                                                                                                           |

## Evidence

| Query | Rounds | Execute benefit | Join node                                      |
| ----- | -----: | --------------: | ---------------------------------------------- |
| q3    | 11     | -1.42%          | control, hash chain retained                   |
| q5    | 11     | -0.60%          | control, hash chain retained                   |
| q7    | 21     | +15.76%         | join8 102.5 -> 44.0 ms, buckets 2,097,152 -> 0 |
| q9    | 21     | +7.81%          | join11 61.7 -> 13.1 ms, buckets 2,097,152 -> 0 |
| q12   | 21     | +5.95%          | join4 25.4 -> 5.1 ms, buckets 1,048,576 -> 0   |

## Verification gates

- `make test`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check` and PR CI gates.
- Every paired benchmark run verified exact oracle; all 19 SF1 query fixtures
  executed successfully with candidate binary.

## Boundaries and next

- Local host is shared; use paired medians and node deltas, and refresh
  official SF2 44 receipts + 22-query profile when SF2 raw fixture is restored.
- Next: extend ordered merge handling to chain-fused inner joins without
  disabling chain, then target remaining scan decode and fidx/pidx bridge.
