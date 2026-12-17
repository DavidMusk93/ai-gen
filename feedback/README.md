# feedback/

Numbered design notes: one file per decision, proposal, measurement, or rejected
idea, in the order it was written. The convention matches the other members of
this family -- a `feedback/NNNN-slug.md` file with front-matter and a fixed
section shape, so a reader can tell at a glance what was decided, on what
evidence, and what is still open.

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

| #                                                 | Title                                                                          | Status |
| ------------------------------------------------- | ------------------------------------------------------------------------------ | ------ |
| [0001](0001-milestone-one.md)                     | Milestone one: TPC-H Q1 from a plan                                            | done   |
| [0002](0002-autonomy-loop.md)                     | The autonomy loop: auto-bench decides, auto-plan chooses the next round        | done   |
| [0003](0003-masked-simd-and-tolerance.md)         | masked_simd measured, and the exactness gate corrected to allow reassociation  | done   |
| [0004](0004-prefilter-and-cost-split.md)          | prefilter rejected, and the cost split that redirects the next candidate       | done   |
| [0005](0005-vec4-and-margin-rule.md)              | vec4: the cost split named the bottleneck, the candidate that attacked it won  | done   |
| [0006](0006-per-plan-decisions-and-plan-space.md) | Decisions are per plan; broadening the plan space found a 41.7% win            | done   |
| [0007](0007-open-domain-and-the-moat.md)          | Open-domain grouping works, and the closed domain turns out not to be the moat | done   |
| [0008](0008-hash-vec4-and-domain-cost.md)         | hash_vec4 closes the open-domain gap, and the domain costs +-4%                | done   |
| [0009](0009-block-pruning-and-layout.md)          | Block pruning pays 1.7x on clustered data and nothing on unclustered           | done   |
| [0010](0010-local-partial-stage.md)               | A second operator stage: block-local accumulation beats scalar, loses to vec4  | done   |
