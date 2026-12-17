# Fixed-domain group pipeline

The pre-implementation model has seven rows, two-row batches and six groups.
Direct indexing and masked reductions progress independently and must preserve
the exact grouped sum/count prefix. The final selected row is in a partial batch.
`GroupPipeline-tail.cfg` must violate DirectComplete; the alias mutation changes
radix2 to1 and must violate DirectPrefix. The correct model is rerun afterward.

```text
[immutable rows] -> [batch with complete tail] -> [group expression]
                                                     |
                             direct or masked accumulation
                                                     |
                                         [exact group sums/counts]
```

This is a hand-authored mechanism projection, not the complete state graph.
The raw TLC dump is the checked graph. File validation, machine-code safety,
performance and strict floating point averages are outside this finite model.
Implementation alignment and production-width tail/LLVM stride replays are
separate gates; a model pass alone does not verify generated machine code.
