---
id: "0063"
title: "Multi-scenario TPC-H suite, shared source identity and SOTA boundary"
status: done
priority: P0
area: [measurement, tools, q3, flow, sota]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Move optimization comparisons from single kernels to a multi-query suite and make SOTA claims conditional on complete TPC-H evidence"
compat: "Existing single-receipt auto_plan, flow/Q6/Q3 grid tools and historical receipts keep their contracts; suite mode is additive."
---

# Multi-scenario TPC-H suite and SOTA boundary

## Summary

The previous comparisons were concentrated on two single-table flow queries
(Q1 and Q6).

This note moves the comparison unit to a multi-scenario TPC-H subset with
one shared identity and host contract: Q1 (multi-aggregate group-by), Q6
(selective filter plus exact sum/count) and Q3 (two-table join,

per-order aggregation and top-10 answer check), at SF1 and SF2 on the
physical host with one pinned core, threads=1, LLVM 14.0.6 and DuckDB 2.0.1.

| Scenario | ai-gen ms | DuckDB 2.0.1 ms | ai-gen / DuckDB | Interpretation                  |
| -------- | --------: | --------------: | --------------: | ------------------------------- |
| Q1 SF1   | 5.859     | 249.649         | 0.023469        | ai-gen wins, aggregate shape    |
| Q1 SF2   | 11.588    | 489.683         | 0.023664        | ai-gen wins, aggregate shape    |
| Q3 SF1   | 74.952    | 74.209          | 1.010008        | join kernel 1.0% slower, parity |
| Q3 SF2   | 108.825   | 156.391         | 0.695854        | ai-gen wins, join shape         |
| Q6 SF1   | 2.721     | 23.643          | 0.115101        | ai-gen wins, selective filter   |
| Q6 SF2   | 5.732     | 46.120          | 0.124274        | ai-gen wins, selective filter   |

All six receipts are quiet-host and stability eligible. The geometric mean
ratio is 0.133193 (7.51x) over the five winning scenarios and one losing
scenario; the worst ratio is 1.010008.

The tooling verdict is `bounded-specialized-suite`, not general SOTA.

## Architecture / Flow

```text
graph: flat
[compare_flow q1/q6: repo_digest + core quiet + exact integer atoms]
[compare_q3: repo_digest + core quiet + top-10 answer check]
                              |
                              v
                [suite manifest: query, scale, tpch_complete]
                              |
                              v
       [auto_plan --suite: per-receipt exact/quiet/source/host checks]
                              |
                              v
     [geometric mean + best/worst + bounded verdict + general SOTA gate]
```

`scripts/source_identity.py` hashes all C sources, headers, Python tools,
tests and Makefile into one `repo_digest`; flow, Q6 and Q3 comparison
receipts carry the same digest.

The suite planner refuses missing or stale source identity, host or lane
mismatches, unquiet/ineligible receipts, unbound Q3 answers and inconsistent
protocols.

`general_sota` remains false until all 22 TPC-H queries are represented with
complete semantics; `within_declared_suite` only certifies the declared
subset.

`compare_q3.py` now pins to the selected core, samples the core/sibling
quiet gate before and after, records source/lane/binary identity, requires
the single-partition top-10 answer to match DuckDB, and emits the same

protocol fields (`order`, `threads`, `live_lanes`, `median_ns`,
`relative_mad`) as the flow comparisons.

The selected single-partition arm is used because the grid arm does not
compare its top-10 answer against DuckDB; its boundary is explicit.

## Code targets

| Target                                 | Change                                                                                                           |
| -------------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| `scripts/source_identity.py`           | Shared repo digest over include/src/scripts/tests/Makefile                                                       |
| `scripts/flow_protocol.py`             | Add `repo_digest` to flow/Q6 receipts                                                                            |
| `scripts/q6_protocol.py`               | Add `repo_digest` to Q6 receipts                                                                                 |
| `scripts/compare_q3.py`                | Core affinity, quiet gate, source/lane/binary identity, unified protocol, exact top-10 eligibility               |
| `scripts/auto_plan.py`                 | Add `--suite MANIFEST` mode with evidence checks, geomean summary and explicit `sota` verdict                    |
| `tests/test_auto_plan.py`              | `SuiteContract` tests for bounded verdict, coverage gap, stale source, host mismatch, unquiet and unbound answer |
| `tests/test_compare_q3.py`             | Add scripts import path for loaded module tests                                                                  |
| `Makefile`                             | Add `test-suite-tools` target; add feedback 0063 to docs gate                                                    |
| `docs/receipts/tpch-suite-2026-12-18/` | Six source-bound comparison receipts, manifest and suite plan                                                    |

## Verification gates

`make test-suite-tools` runs the new suite contracts plus the Q3 comparison
guards; `make test-flow-tools` keeps the flow export/compare contracts.

All six suite receipts carry the same `repo_digest` and host identity, pass
`eligible`, and are linked through `manifest.json`; `plan-suite.json`
reports zero unresolved items and `general_sota: false`.

Local md-lint checks the README and all feedback notes; code-lint checks
every changed Python source.

Existing C gates (`make test`, `make test-filc`, `make test-asan`,
`make test-lane`, `make check-policy`, `make release-flow`) remain required
before commit.

## Decision log

| Observation                                                 | Decision                                                                                  |
| ----------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Prior evidence only covered Q1/Q6 single-table kernels      | Add Q3 join/aggregation/top-10 as a third complex scenario in the shared suite            |
| Q3 SF1 ratio is 1.010 (slightly slower), Q3 SF2 is 0.696    | Report the loss; do not claim uniform SOTA or hide worst case                             |
| Flow and Q3 receipts had different identity/protocol fields | Add shared `repo_digest`, core quiet gate and unified comparison protocol                 |
| Single-receipt auto-plan cannot assess a suite              | Add additive `--suite` mode with source/host/exact/quiet checks and explicit SOTA gate    |
| Only 3/22 TPC-H queries and Q3 has boundary gaps            | `general_sota` stays false; `bounded-specialized-suite` is the only supported claim       |
| Next optimization targets need complex scenarios            | Prioritize join SF1 parity and additional multi-table TPC-H queries before more Q1 tuning |
