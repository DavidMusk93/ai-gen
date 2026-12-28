# Using ai-gen infrastructure to optimize fidx and pidx

The advisor now accepts `domain=fidx` and `domain=pidx` scenarios and ranks
index-specific levers alongside the original full-chain levers. This page is
the concrete reuse plan for the next external index rounds.

## What to reuse, what not to copy

| ai-gen layer                               | Reuse in fidx/pidx                                                                                                 | Do not copy                      |
| ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------ | -------------------------------- |
| Exact oracle + paired alternating protocol | Same-input/same-index paired A/B, MAD gate, predeclared 1% floor, quiet-core check                                 | raw TSV plan/JIT engine          |
| Normalized profile facts                   | build/query/open/decode/merge phase shares, rows/bytes/terms/postings, blocks seen/skipped, candidate/exact counts | query-name policy rules          |
| Advisor model                              | `optimization_advisor.py predict` with `domain=fidx/pidx` and `index_*` features                                   | full-chain-specific features     |
| Feedback/receipt sediment                  | every decision gets a numbered note + JSON receipt; feedback rows train the gated historical prior                 | one-off local scripts            |
| Holdout regression                         | hold out one index corpus/round, retrain and compare rank/error                                                    | mixing indexed vs unindexed arms |

## Scenario contract

Input JSON (also usable through `predict --scenario`):

```json
{
  "domain": "pidx",
  "rows": 20000,
  "build_ns": 13670000000,
  "query_ns": 3034000,
  "index_bytes": 35511956,
  "corpus_bytes": 69000000,
  "blocks_seen": 265,
  "blocks_skipped": 179,
  "candidate_rows": 4352
}
```

- Mapped facts: `index_build_share`, `index_query_share`,
  `index_bytes_ratio`, `index_candidate_ratio`, `index_block_skip_ratio`.
- `domain_fidx`/`domain_pidx` are one-hot flags; recommendation is restricted
  to index levers for those domains.
- Objective scores still use the CPU/cache/memory proxy dimensions.

## fidx next round

1. Build a small `bench_fidx` wrapper around `tests/test_fidx.c` that reads a
   recipe, prints per-phase timings and normalized facts, and verifies the
   exact-row oracle for EQ, PREFIX and multi-column AND.
2. Run paired A/B on the same raw TSV + same sidecar policy (never indexed vs
   unindexed): baseline sidecar vs block-aligned hash layout, then
   cardinality-ordered multi-column intersection and prefix cache.
3. Feed receipts/feedback into `domain_trials.json` and retrain; holdout one
   column/cardinality regime to check candidate ranking and predicted gain.
4. Metrics: lookup ns/probe, candidate ratio, sidecar bytes, build ms; keep
   exact-row and zero-false-negative gates.

## pidx next round

1. Reuse existing pidx `bench/compare` and `auto-bench` receipts as the
   measurement source; add a profile emitter matching the scenario contract
   (build/open/query phases, section bytes, blocks seen/skipped, postings).
2. Start from the cost-model frontier, not from guesswork: split posting/width
   streams, dictionary restart tuning, header-only block skipping / driver
   intersection, bounded builder bookkeeping, then SIMD unpack or parallelism.
3. Require `pidx_search_reference` oracle equality, result digest equality and
   MAD gate before any win claim; compare baseline vs candidate on the same
   snapshot/corpus policy.
4. Ingest pidx feedback notes + receipts into the historical prior, hold out
   the latest round, and report rank/error and measured latency delta.

## Current domain evidence

- `domain_trials.json` contains 16 measured rows.
- pidx auto-bench receipt margins are imported with revision `e0f296a`.
- fidx fixture EQ probe evidence comes from `feedback/0159`.
- Rows train the gated action prior; they remain hypotheses until paired
  fidx/pidx benchmark rounds above are run.
