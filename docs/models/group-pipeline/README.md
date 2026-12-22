# Fixed-domain group pipeline

The pre-implementation model has seven rows, four-row batches, six groups,
eight packed lanes and two vector row lanes.

Direct indexing, masked reductions, packed vector lanes and tiled vector row
lanes progress independently and must preserve the exact grouped sum/count
prefix. The final selected row is in a partial batch.

`GroupPipeline-tail.cfg` must violate DirectComplete;
`GroupPipeline-alias.cfg` changes radix2 to1 and must violate DirectPrefix;
`GroupPipeline-dropmask.cfg` accumulates the ineligible row and must violate

PackedComplete; `GroupPipeline-misplace.cfg` swaps price and count lanes and
must violate PackedPrefix.

`GroupPipeline-vectortail.cfg` drops scalar remainder rows and must violate
VectorPrefix; `GroupPipeline-vectormask.cfg` accumulates an ineligible row
in vector lanes and must violate VectorPrefix;

`GroupPipeline-vectorlane.cfg` swaps vector row lanes and must violate
VectorPrefix; `GroupPipeline-skippresent.cfg` omits a group whose raw rows
exist and must also violate VectorPrefix.

The correct model is rerun afterward.

```text
[immutable rows] -> [cache-tiled batch with complete tail] -> [group expression]
                                                               |
                    direct, masked, packed or vector row lanes
                                                               |
                                               [exact group sums/counts]
```

This is a hand-authored mechanism projection, not the complete state graph.
The raw TLC dump is the checked graph.

File parsing, machine-code safety, performance, cache residency and strict
floating point averages are outside this finite model.

Implementation alignment and production-width tail/LLVM
stride/packed-lane/vector-mask replays are separate gates; a model pass
alone does not verify generated machine code.
