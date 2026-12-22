---
id: "0048"
title: "Physical-host baseline against DuckDB 2.0.1; batch eight remains below the margin"
status: done
priority: P0
area: [join, measurement, tools]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Replace the old virtual-host DuckDB baseline and resolve the pending batch comparison without changing thresholds"
compat: "Comparison receipts now include versions, host, worker alignment, paired ratios and stability; the measured kernel remains revision 4065593."
---

## Summary

Timing correction: 0052 found early shared-table clearing in timed fused
arms. The historical numbers below are preserved and cannot support
correct-query performance claims.

Model and clear-disabled exactness evidence is separate. Use 0053 for
requalified counts and DuckDB comparisons; buffer/b8 timings need
correct-protocol remeasurement.

DuckDB **2.0.1** is the latest stable version returned by public PyPI during
this run, and the installed wheel reports the same version.

Measurements use a physical Xeon Platinum 8336C, 128 logical CPUs, with both
engines bound to cores 16-17 or 16-19. Each comparison contains 11
alternating paired rounds.

| Dataset / threads | ai-gen median ms | DuckDB median ms | Median paired ratio | ai-gen wins |
| ----------------- | ---------------- | ---------------- | ------------------- | ----------- |
| SF1 / 2           | 36.669           | 47.266           | 0.774               | 11/11       |
| SF1 / 4           | 26.430           | 33.669           | 0.834               | 10/11       |
| SF2 / 2           | 77.510           | 97.685           | 0.793               | 11/11       |
| SF2 / 4           | 53.732           | 59.029           | 0.926               | 10/11       |

Every comparison passes the unchanged relMAD <= 0.10 and host-load gates. The
latest-engine advantage is substantially smaller than the historical DuckDB
1.1.3 result. Those old ratios are not evidence for this engine or host.

The pending 21-round scalar/b8 grid is also stable: **26.564 vs 26.810 ms**,
relMAD 0.015/0.013.

`auto_plan.py` carries scalar forward for its lower compile CPU but declares
the **0.92%** difference unresolved under the 3% margin. Neither candidate
is rejected; batching has no demonstrated gain here.

## Architecture / Flow

```text
graph: flat
[same generated TPC-H values]
              |
              v
[ai-gen columns / DuckDB in-memory tables]
              |
              v
[aligned CPU affinity and worker counts]
              |
              v
[alternating paired rounds -> raw samples -> stability gate]
```

Two workers use `shared2_slots_fused`; four use `shared4_slots_lowhash`. These are
separate aligned comparisons, not a thread-scaling experiment with identical
plan flags. Capacity is 2,097,152 at SF1 and 4,194,304 at SF2.

The existing grid clamps an internal run to three visits. Each ai-gen arm in
an outer pair therefore reports a median of three kernel visits; DuckDB
reports one query execution.

Receipts disclose this asymmetry rather than calling the protocol 11 single
kernel executions.

This is the repository's two-table Q3-shaped query, without the customer
market segment predicate. File parsing and JIT compilation are outside
kernel timers.

The grid checks every group against the C oracle; cross-engine top-10
checking remains explicitly skipped for parallel arms. These timings are not
end-to-end SQL-engine latency or full canonical TPC-H Q3 certification.

## Code targets

`scripts/compare_q3.py` rejects mismatched worker counts before loading
data, forwards the cutoff to both engines, and records engine version,
binary digest, affinity, load samples, paired ratios and relMAD.

Tests cover owner parsing, thread refusal and preservation of paired round
order.

`docs/receipts/compare-q3-*-duckdb2-2026-12-17.json` contains all four
comparisons.

`join-grid-batch-physical-2026-12-17.json` and
`join-plan-batch-physical-2026-12-17.json` preserve the grid and tool
decision.

`perf-join-baseline-2026-12-17.json` records the perf counters and their
scope.

## Verification gates

Baseline lane build, `make test-lane`, `make verify`, `make check-policy`,
and Fil-C 0.686 portable gates pass. The new comparison tests failed before
the guard implementation and pass afterwards.

Native code-lint passes for both Python files; Markdown and public-tree
gates are required before commit.

Perf reports 8.886 billion cycles, 11.663 billion instructions, IPC 1.31,
41.663 million cache misses, and 108.319 million branch misses.

Counters cover the whole benchmark process, including oracle, preparation
and JIT; they cannot be attributed to the steady-state probe alone.

Collection was separate from paired measurement and did not contend with
corpus export.

## Decision log

| Date       | Decision                                                                                                                                  |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep scalar and b8; 0.92% does not meet the 3% margin.                                                                                    |
| 2026-12-17 | Replace old DuckDB comparisons with versioned physical-host receipts; do not reuse the historical speedup.                                |
| 2026-12-17 | Next evaluate counts 8B to 4B, with zero-initialization and whole-input bounds modelled before implementation.                            |
| 2026-12-17 | Afterwards evaluate fused per-bucket build buffers; no separate materialized scatter and no automatic policy promotion without a receipt. |
