# Fixed-domain group pipeline

The pre-implementation model has seven rows, two-row batches, six groups and
eight packed lanes. Direct indexing, masked reductions and packed vector lanes
progress independently and must preserve the exact grouped sum/count prefix.
The final selected row is in a partial batch. `GroupPipeline-tail.cfg` must
violate DirectComplete; `GroupPipeline-alias.cfg` changes radix2 to1 and must
violate DirectPrefix. `GroupPipeline-dropmask.cfg` accumulates the ineligible
row and must violate PackedPrefix; `GroupPipeline-misplace.cfg` swaps price and
count lanes and must also violate PackedPrefix. The correct model is rerun
afterward.

```text
[immutable rows] -> [batch with complete tail] -> [group expression]
                                                     |
                    direct, masked or packed lanes
                                                     |
                                         [exact group sums/counts]
```

This is a hand-authored mechanism projection, not the complete state graph.
The raw TLC dump is the checked graph. File validation, machine-code safety,
performance and strict floating point averages are outside this finite model.
Implementation alignment and production-width tail/LLVM stride/packed-lane
replays are separate gates; a model pass alone does not verify generated
machine code.
