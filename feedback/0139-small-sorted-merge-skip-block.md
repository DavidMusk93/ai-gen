---
id: "0139"
title: "Tiny predicate-free sorted merges: narrow scalar skip-block admission"
status: done
priority: P1
area: [tpch, admission, sorted-merge, skip-block, q2, q20, q21, optimization]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Cut native cold single-run latency for tiny predicate-free sorted-merge closure joins by replacing wide skip/match masks with probe_skip_block=2 and the scalar match loop"
compat: "Changes the native default admission in src/aigen_join_bench.c only for predicate-free sorted merges with build_rows <= 1024 and probe_rows <= 8192; larger sparse/dense cases keep existing skip-block or mask paths. Adds optimization pattern small_sorted_merge_skip_block, refreshes all 46 TPC-H suite and Parquet receipts at digest 37e93b3bfda18194b94f8d0036dc75bac47ad9d49d74396ae484c9266fc42efd, and keeps 46-scenario general-tpch-sota with next_action=terminal."
---

# Tiny predicate-free sorted merges: narrow scalar skip-block admission

## Summary

The aligned Q2/Q20/Q21 native closures satisfy the sorted-merge regime
(`sorted_merge=1`, no build or probe predicates, build_rows 412-947,
probe_rows 186-8,147), but default admission chose wide skip/match masks
designed for large probes.

At the receipt protocol's cold single-kernel dispatch they spent most cycles
in mask setup and vector block handling.

A paired same-binary A/B shows a two-row probe skip block with the scalar
match loop cuts latency by 46.5%-79.0% with exact answers and quiet-verified
receipts.

The new admission is based only on normalized workload facts, not query names.

All 46 TPC-H suite and Parquet receipts were refreshed at the new source
digest; the suite stays 22/22 complete, 0 unresolved, `general-tpch-sota`,
and `next_action=terminal` with geometric mean 0.029682 (33.69x).

### Exploration 1 (accepted): small sorted-merge skip-block admission

- `src/aigen_join_bench.c` now identifies `small_sorted_closure`:
  no semi filter, no build/probe predicates, `build_rows <= 1024` and
  `probe_rows <= 8192`, inside the existing sorted-merge admission.
- Such cases select `match_mask=0`, `skip_mask=0`, `probe_skip_block=2`,
  `probe_skip_binary=1` and the native target; existing low-selectivity and
  dense mask paths are unchanged.
- `AIGEN_JOIN_FUSED=1` still forces the dense baseline path for ablation.
- `scripts/optimization_patterns.py` adds the declarative candidate rule
  `small_sorted_merge_skip_block` (old `skip_mask=1, probe_skip_block=0`
  facts); the refreshed receipts report `skip_mask=0, probe_skip_block=2`,
  so the candidate no longer matches and auto-plan stays terminal.

### Exploration 2 (accepted): scalar match and block size sweep

| Variant (cold `repeats=1`)  | Q2 SF1  | Q20 SF1 | Q21 SF1 | Outcome       |
| --------------------------- | ------: | ------: | ------: | ------------- |
| dense wide skip/match       | 11.3 us | 10.7 us | 18.1 us | baseline      |
| skip block 2 + mask match   | 10.1 us | 6.3 us  | 12.1 us | partial       |
| skip block 4 + scalar match | 4.6 us  | 4.2 us  | 10.5 us | slower than 2 |
| skip block 8 + scalar match | 4.7 us  | 5.4 us  | 11.5 us | slower than 2 |
| skip block 2 + scalar match | 2.9 us  | 3.4 us  | 9.6 us  | accepted      |

- Block sizes 4, 8, 16 and 32 and the mask-based match loop were all slower
  than block 2 with the scalar match loop on the cold protocol.
- Only Q2, Q20 and Q21 SF1/SF2 match the new admission condition in the
  declared suite; Q16/Q9/Q22 retain their previous paths.

### Exploration 3 (accepted): suite and Parquet refresh

- Refreshed all 46 TPC-H compare receipts at digest
  `37e93b3bfda18194b94f8d0036dc75bac47ad9d49d74396ae484c9266fc42efd`.
- Refreshed Parquet read/write compare and write-grid receipts at the same
  digest; read ratios 0.233678/0.256683 and write ratios
  0.280702/0.292003.
- Suite summary: 46 scenarios, 22 distinct queries, 2 scales, 0 unresolved,
  46 wins, worst 0.408839, geometric mean 0.029682 (33.69x), 8 rules,
  6 matched patterns, 0 candidate hypotheses, `next_action=terminal`.

## Architecture / Flow

```text
+-------------------------------------+
| layer: native workload facts        |
| sorted_merge, rows, predicates      |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: admission predicate          |
| tiny predicate-free closure         |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: generated join kernel        |
| block2 skip -> scalar match         |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: exact suite receipts         |
| 46 scenarios, terminal, 33.60x      |
+-------------------------------------+
```

## Code and receipt targets

| Target                                                                    | Change                                                     |
| ------------------------------------------------------------------------- | ---------------------------------------------------------- |
| `src/aigen_join_bench.c`                                                  | Native admission for tiny predicate-free sorted merges     |
| `scripts/optimization_patterns.py`                                        | Declarative `small_sorted_merge_skip_block` candidate rule |
| `tests/test_auto_plan.py`                                                 | Pattern match and promoted-fact tests                      |
| `docs/receipts/tpch-small-sorted-merge-skip-block-ab-2026-12-23.json`     | Paired same-binary A/B receipt                             |
| `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/`                   | Refreshed 46-scenario manifest, plan and receipts          |
| `docs/receipts/parquet-small-merge-refresh-2026-12-23/`                   | Refreshed Parquet receipts and write grids                 |
| `docs/tpch-suite.md`, `docs/parquet.md`, `docs/fair-tpch.md`, `README.md` | Updated active results and links                           |

## Verification gates

- Paired A/B: 21 alternating rounds per case on quiet cores; all six cases
  eligible, exact kernel answers/digests equal between arms, relMAD <= 0.10.
- Suite refresh: 46/46 scenario receipts eligible, quiet-verified, exact
  against DuckDB; auto-plan emits `general-tpch-sota` and `terminal`.
- Parquet refresh: read/write compare receipts eligible and exact; write-grid
  carries `adaptive_mixed_turbo`.
- `python3 -m unittest tests.test_auto_plan`, `make test-suite-tools`,
  `make lint-docs`, `md-lint check`, `check-public-tree.py` and
  `git diff --check`.

## Results

### Paired A/B (native cold single-kernel protocol)

Ratio is `candidate / baseline`; improvement is `1 - ratio`.

| Query | Scale | Baseline | Candidate | Ratio    | Improvement | relMAD (base / cand) | Exact |
| ----- | ----- | -------: | --------: | -------: | ----------: | -------------------- | ----- |
| Q2    | SF1   | 11737 ns | 2882 ns   | 0.245548 | 75.45%      | 0.04541 / 0.07183    | true  |
| Q2    | SF2   | 22603 ns | 4758 ns   | 0.210503 | 78.95%      | 0.03265 / 0.04414    | true  |
| Q20   | SF1   | 10813 ns | 3415 ns   | 0.315824 | 68.42%      | 0.02414 / 0.05007    | true  |
| Q20   | SF2   | 20401 ns | 6906 ns   | 0.338513 | 66.15%      | 0.01073 / 0.02027    | true  |
| Q21   | SF1   | 17957 ns | 9609 ns   | 0.535112 | 46.49%      | 0.03119 / 0.06223    | true  |
| Q21   | SF2   | 34134 ns | 16471 ns  | 0.482539 | 51.75%      | 0.02502 / 0.01293    | true  |

### Refreshed suite and Parquet

Suite geometric mean improves from 0.034464 (29.02x) to 0.029682 (33.69x)
with 46 wins and 0 unresolved items.

Aligned-query examples in the refreshed suite receipts: Q2 SF1 2.723 us /
12.869 ms (0.000212), Q20 SF1 3.413 us / 49.397 ms (0.000069), Q21 SF2
16.536 us / 275.529 ms (0.000060).

Parquet read ratios remain below DuckDB (0.229797 / 0.256366) and write
ratios remain within the 5% byte budget (0.283993 / 0.289350).

## Decision log

| Observation                                                        | Decision                                                      |
| ------------------------------------------------------------------ | ------------------------------------------------------------- |
| Tiny predicate-free sorted merges paid wide mask overhead          | Admit narrow block2 scalar skip/match by fact-based rule      |
| Block 2 with scalar match beat blocks 4/8/16/32 and mask match     | Select `probe_skip_block=2`, `match_mask=0`                   |
| Candidate rule matched old `skip_mask=1, probe_skip_block=0` facts | Keep as candidate hypothesis; refreshed facts no longer match |
| New digest invalidated suite/Parquet receipts                      | Refresh all 46 suite and Parquet receipts at new digest       |

## Remaining Unknowns

- The threshold `build_rows <= 1024 and probe_rows <= 8192` is calibrated on
  the declared SF1/SF2 closure shapes; new scales or queries may need a
  broader measured sweep.
- Generated scalar skip/match is only admitted for predicate-free sorted
  merges; predicate-bearing sparse/dense paths retain their measured masks.
- The paired A/B uses the same binary with `AIGEN_JOIN_FUSED=1` as the
  baseline toggle; cold kernel timing follows the receipt protocol's
  one-kernel-per-process measurement.
