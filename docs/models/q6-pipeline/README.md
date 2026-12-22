# Q6 encoded pipeline model

`Q6Pipeline.tla` models seven immutable rows and two-row batches with one
worker. Decode completes before the staged consumer runs. Fused execution
selects the same rows in order and preserves the partial final batch.

The config selects TypeOK, BufferBound, StagedPrefix, FusedPrefix,
StagedComplete, FusedComplete and SameRevenue. Selected rows are1,4,7 with
integer revenue75.

`DropTail=TRUE` skips the selected final row and must violate FusedComplete.
The correct config is rerun after that counterexample.

`scope.json` maps the transitions to `emit_loop` and `aigen_q6_run`, records
source files and names the separate implementation replay.

Real JIT tests cover both2048-row boundaries, zero input, every predicate
boundary and generic/native staged/fused exactness.

A production-width tail mutation truncates4097 to4096 rows and loses one
selected row and its exact revenue.

```text
[immutable encoded input]
         |
         +--> [decode batch] --> [aggregate batch] --+
         |                                         |
         +--> [fused batch] -----------------------+
                                                   |
                                      [advance exact batch size]
                                                   |
                                      [include partial tail]
```

This is a projection of the mechanism, not the complete checked state graph.
The raw state graph and TLC logs are retained with the formal receipts.

The abstraction replaces physical byte values with immutable row identities;
file parsing, machine-code memory safety, fairness, parallel execution and
performance are outside its bounds.

Production uses batch2048, the finite model uses batch2. Tests connect the
selected-tail trace to the real kernel.
