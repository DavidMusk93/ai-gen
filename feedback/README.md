# feedback/

Numbered design notes: one file per decision, proposal, measurement, or rejected
idea, in the order it was written. The convention matches the other members of
this family -- a `feedback/NNNN-slug.md` file with front-matter and a fixed
section shape, so a reader can tell at a glance what was decided, on what
evidence, and what is still open.

Current timing authority: 0052 corrects the shared-table clear protocol and
withdraws affected historical fused-clear claims. 0053 records correct-protocol
one-percent optimization rounds and fresh DuckDB 2.0.1 comparisons. 0054 adds
the independent complete Q6 encoded pipeline, native target and package energy.
0055 adds bounded composable flow IR and complete Q1 physical-host evidence.
0056 adds the packed vector accumulator and its physical Q1 evidence.
0057 expands validation to complete Q1 and Q6 at both scales plus randomized
plans, with per-plan strategy decisions. 0058 adds cache-tiled vector row lanes
and freeze-preserved merge-masked accumulation for Q1/Q6. 0059 adds admitted
present-group specialization to the vector code generator. 0060 measures six
input allocator candidates per query and scale and keeps the measured best
practice instead of assuming one universal allocator. 0061 attacks the Q1
vector port bottleneck with admitted sum-width packing and narrow multiply
dynamic implementation, while moving the freeze-passthru pattern into jitkit.
0062 generalizes the dynamic packing to all pairs allowed by the per-lane
batch bound and splits low/high halves before horizontal reduction. 0063 moves
comparison evidence to a multi-scenario TPC-H suite (Q1/Q3/Q6 at SF1/SF2),
adds shared source identity and suite-level `auto_plan` gates, and keeps the
SOTA claim explicitly bounded because only 3 of 22 queries and one partial
join shape are measured. 0064 promotes bounds-derived compact sums and 32-bit
counts for the single-thread Q3 join layout after paired grid ablations. 0065
rejects sequential-looking low-hash build order, selects the runtime filter
from admitted cardinality/load with threshold 0.23, and aligns four-thread Q3
workers, pinned cores and DuckDB threads with DuckDB top-10 verification. 0066
uses kernel perf attribution to add an aligned blocked-bloom word and hoisted io
pointers, promotes both through adaptive candidates, and rejects the scalar
branchless predicate block with paired grid numbers.

```text
---
id: "0001"
title: "..."
status: done            # proposal | in-progress | done | rejected
priority: P1 | P2 | P3
area: [plan, codegen, perf, tools, ...]
created: YYYY-MM-DD
updated: YYYY-MM-DD
target_gain: "..."
compat: "..."
---
```

Sections: **Summary**, **Architecture / Flow**, **Code targets**, **Verification
gates**, **Decision log**. A rejected proposal keeps the same file and flips
`status` to `rejected` with the measurement that killed it in the decision log --
deleting it would lose the reason.

A note is the durable record of *why*; the commit message records *what*.

| #                                                 | Title                                                                 | Status |
| ------------------------------------------------- | --------------------------------------------------------------------- | ------ |
| [0001](0001-milestone-one.md)                     | Milestone one: TPC-H Q1 from a plan                                   | done   |
| [0002](0002-autonomy-loop.md)                     | The autonomy loop                                                     | done   |
| [0003](0003-masked-simd-and-tolerance.md)         | masked_simd measured; exactness gate corrected                        | done   |
| [0004](0004-prefilter-and-cost-split.md)          | prefilter rejected; the cost split                                    | done   |
| [0005](0005-vec4-and-margin-rule.md)              | vec4: the cost split named the bottleneck                             | done   |
| [0006](0006-per-plan-decisions-and-plan-space.md) | Decisions are per plan                                                | done   |
| [0007](0007-open-domain-and-the-moat.md)          | Open domain; the closed domain is not the moat                        | done   |
| [0008](0008-hash-vec4-and-domain-cost.md)         | hash_vec4; domain cost +-4%                                           | done   |
| [0009](0009-block-pruning-and-layout.md)          | Block pruning pays on clustered data only                             | done   |
| [0010](0010-local-partial-stage.md)               | A second operator stage: block-local accumulation                     | done   |
| [0011](0011-join-pipeline.md)                     | The join pipeline as a reference                                      | done   |
| [0012](0012-join-kernel.md)                       | The join kernel exists and is exact; at SF1 it loses to DuckDB        | done   |
| [0048](0048-physical-duckdb2-baseline.md)         | Physical-host baseline against DuckDB 2.0.1                           | done   |
| [0049](0049-compact-counts-physical.md)           | Compact counts pass both physical-host scales                         | done   |
| [0050](0050-single-pass-build-buffer.md)          | Buffered build correctness; historical timing needs remeasurement     | done   |
| [0051](0051-late-stage-margin-and-batch.md)       | One-percent floor; historical b8 timing needs remeasurement           | done   |
| [0052](0052-timed-clear-protocol.md)              | Correct the timed clear barrier and withdraw affected claims          | done   |
| [0053](0053-count-entry-late-stage.md)            | Count entry gains and corrected DuckDB 2.0.1 comparisons              | done   |
| [0054](0054-q6-encoded-pipeline.md)               | Q6 encoded fusion, native target and paired package energy            | done   |
| [0055](0055-composable-flow-q1.md)                | Composable flow IR and complete Q1 physical-host evidence             | done   |
| [0056](0056-packed-vector-accumulator.md)         | Packed vector accumulator: branchless mask and physical Q1 gain       | done   |
| [0057](0057-expanded-validation-q1-q6.md)         | Expanded validation: complete Q1/Q6, per-plan decisions, random plans | done   |
| [0058](0058-vector-tile-q1-q6.md)                 | Cache-tiled vector row lanes: Q1 and Q6 physical gains                | done   |
| [0059](0059-present-group-vector.md)              | Present-group specialization for vector accumulation                  | done   |
| [0060](0060-flow-allocator.md)                    | Measured flow input allocators: hugepage default, mmap startup trade  | done   |
| [0061](0061-cpu-pipeline-vector.md)               | CPU pipeline: dynamic sum-width packing and narrow multiply           | done   |
| [0062](0062-multipack-pipeline.md)                | CPU pipeline: batch-lane multi-pair packing and split-half reduction  | done   |
| [0063](0063-tpch-suite-and-sota.md)               | Multi-scenario TPC-H suite, source identity and SOTA boundary         | done   |
| [0064](0064-join-resource-layout.md)              | Q3 join resource layout: compact sums and 32-bit counts               | done   |
| [0065](0065-join-cardinality-adaptive.md)         | Join build order, adaptive runtime filter and aligned threads         | done   |
| [0066](0066-join-perf-paths.md)                   | Perf-guided join: blocked bloom, hoisted pointers, rejected mask      | done   |
