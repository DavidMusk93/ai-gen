---
id: "0190"
title: "W26: flow vector/DAG aggregate bridge for full-chain string-key groups"
status: done
priority: P0
area: [capability-reuse, flow-aggregate, group, advisor-model]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Reuse the existing flow vector/DAG aggregate compiler inside the full-chain tiled group path for eligible two-key string groups with 64-bit integer expression aggregates, cutting q1 group time without duplicating a group kernel."
compat: "Full-chain group semantics and exact oracle unchanged. The bridge admits only wide 64-bit integer aggregate inputs plus two small-domain string keys, loads full-chain columns directly through a flow layout, and falls back to the native group path on narrow types, non-identity selection, or wider group domains."
---

# W26: flow vector/DAG aggregate bridge

## Summary

- Added `src/aigen_rel_flow_bridge.c` and `include/aigen_rel_flow_bridge.h`.
  The full-chain lane prepares one eligible group node into its existing jitkit
  engine through `aigen_flow_prepare_shared_layout`, then streams each scan
  tile directly into the flow `FLOW_PACKED` aggregate kernel. Output rows are
  materialized from the flow result only when every consumer path reaches a
  top-N sort; otherwise the native group path runs.
- Extended the flow engine with `aigen_flow_layout`,
  `aigen_flow_codegen_layout`, `aigen_flow_admit_layout`,
  `aigen_flow_run_layout` and `aigen_flow_prepare_shared_layout`. A layout can
  load wider in-memory columns directly, so full-chain DEC2/i64 columns need no
  per-tile narrowing copy. Narrow i32/date inputs and non-identity selections
  stay on the native path to keep sign/selection semantics exact.
- Capability registry now marks `flow_columnar_aggregate` as
  `reused_in_fullchain` by the bridge (2 reused, 3 legacy-only join/parquet
  gaps). The advisor's `flow_vector_plan_bridge` lever now has real paired
  evidence instead of only a historical mapping.

## Geometry

```text
+---------------------------------------------------------------+
| full-chain tiled chain: raw scan -> optional filters -> group |
+---------------------------------------------------------------+
| group node key is two STR columns + <=8 SUM/COUNT aggregates  |
| -> flow plan (3x2 group domains, <=24 nodes, <=8 sums)       |
| -> aigen_flow_prepare_shared_layout into lane jitkit engine   |
| -> per tile: map string keys + pass int64 columns directly   |
| -> flow aggregate accumulates -> finalize -> group output    |
+---------------------------------------------------------------+
```

## Evidence

SF1 q1 raw-TSV alternating paired runs, core 31, 21 rounds, exact oracle
verified on all 42 timed runs; source-bound receipt under
`docs/receipts/sf1-flow-aggregate-2026-12-28/paired-ab.json`:

| Query | Implementation               | Old -> new        | Paired benefit |
| ----- | ---------------------------- | ----------------- | -------------: |
| q1    | flow vector aggregate bridge | 409.5 -> 342.1 ms | +14.79%        |
| q1    | flow vector aggregate bridge | 84.9 -> 46.2 ms   | +41.24%        |

Separate medians and the paired ratio median can differ under shared-host
drift; the paired benefit is the decision metric.

- Execute benefit is `+14.79%` paired (`409.5 -> 342.1 ms`); the group node
  benefit is `+41.24%` (`84.9 -> 46.2 ms`, 21/21 new runs bridge-handled).
- Compile increased from `17.5` to `23.2 ms` (`-35.64%` paired) because the
  flow module is compiled into the lane engine; net q1 elapsed still improved
  `427.1 -> 365.3 ms` (`-14.47%`). This tradeoff is reported rather than hidden.
- Unit fixture `tests/test_rel_kernel.c::flow_group_bridge_fixture` covers the
  tiled bridge with 3000 rows, three/two string domains, negative DEC2 input,
  exact digest, profile marker, and the wider-domain fallback path.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`, code-lint,
  mr-lint and nmem-lint plus PR CI gates.
- `tests/test_capability_registry.py` verifies the new reused-in-fullchain claim
  and the remaining legacy-only join/parquet gaps.

## Boundaries and next

- Only q1 SF1 is paired here; the local SF2 raw fixture is absent. The bridge
  is generic over eligible two-key string group plans with wide integer
  aggregate inputs, not query-name gated.
- Numeric 32-bit/date and non-identity selection shapes intentionally fall back
  to the native group path; join sorted-merge/policy and parquet source remain
  legacy-only in the capability registry.
