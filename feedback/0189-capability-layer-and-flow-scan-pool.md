---
id: "0189"
title: "Capability reuse layer: flow buddy scan pool and unified advisor action space"
status: done
priority: P0
area: [capability-reuse, scan-buffer, advisor-model, memory-power]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Reuse the existing flow buddy allocator inside the full-chain lane as the single reusable scan buffer pool, and register legacy join/flow/parquet capabilities so the advisor action space and retraining can target real reusable capabilities instead of duplicate implementations."
compat: "Raw scan semantics and exact oracle unchanged; existing raw_tile_open callers keep the malloc fallback. Capability registry test enforces reuse claims against real source calls; legacy-only gaps are recorded honestly."
---

# Capability reuse layer and flow buddy scan pool

## Summary

- Added a capability registry (`docs/models/optimization-advisor/capabilities.json`)
  covering join, flow, parquet and full-chain capabilities. `reused_in_fullchain`
  entries are checked against actual symbols in the consumer source by
  `tests/test_capability_registry.py`.
- Reused the existing `aigen_flow_alloc` buddy allocator in the full-chain lane:
  one lane-owned 4 MiB buddy pool acquires the single aligned scan buffer for
  each raw tile reader and releases it at reader close. Raw tile readers now
  support an external `aigen_raw_buffer_provider`; malloc remains the fallback
  for existing callers.
- Updated the optimization advisor action space with `capability_reuse` and
  cross-engine bridge levers for existing join sorted-merge, flow vector/DAG,
  and parquet fused-scan capabilities; retrained with historical feedback
  mapped to those levers and ran W21 holdout regression.

## Flow buddy scan buffer evidence

SF1 alternating paired runs, exact oracle verified on all 19 queries;
shared-host core 31, 11 rounds:

| Query | Implementation       | Old -> new        | Paired benefit |
| ----- | -------------------- | ----------------- | -------------: |
| q1    | flow buddy scan pool | 308.9 -> 299.3 ms | +2.02%         |
| q6    | flow buddy scan pool | 156.8 -> 165.2 ms | -1.47%         |
| q7    | flow buddy scan pool | 378.2 -> 397.0 ms | +0.10%         |
| q12   | flow buddy scan pool | 270.2 -> 282.6 ms | -0.34%         |
| q19   | flow buddy scan pool | 175.4 -> 155.0 ms | +2.14%         |

Separate medians and the paired ratio median can differ in sign under
shared-host drift; the paired benefit is the decision metric.

- The average total-exec benefit is small (`+0.49%`); the win is one reusable
  scan buffer lifetime through flow buddy instead of per-query malloc/free.
- One backing allocation, zero live blocks after each scan, and allocation/reuse
  counters exposed through `aigen_rel_lane_scan_pool_stats`.

## Capability registry and gaps

- `flow_buddy_allocator` is now `reused_in_fullchain` by `aigen_rel_lane.c`.
- Legacy-only capabilities are recorded honestly: join sorted merge and
  skip-block policy, flow vector/DAG aggregate lane, parquet fused scan source.
  These are now modeled as `capability_reuse` bridge levers rather than being
  reimplemented blindly.
- The advisor now trains on mapped historical join/flow/parquet feedback for
  those bridge levers, plus the flow buddy scan buffer record. Retraining with
  the 28-dimension action space changed dataset rows to 4913 (172 feedback rows
  from 63 notes), LOWO top-1 to 4/21, and restored W21 holdout latency rank to
  2 after excluding the post-W21 capability-reuse lever from historical replay.
  This is the first unified action space step; full runtime bridges for
  join/flow/parquet remain the next implementation work.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`, and PR CI gates.
- `tests/test_capability_registry.py` verifies reuse claims and legacy gaps.
- All 19 generated SF1 query fixtures passed the exact oracle.
