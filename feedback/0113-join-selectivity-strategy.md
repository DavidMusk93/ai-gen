---
id: "0113"
title: "Data-driven join strategy selection: low build selectivity chooses skip-block/binary-tail prefetch"
status: done
priority: P1
area: [tpch, join, q4, q14, strategy, selectivity, codegen, methodology]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Select sorted-merge probe strategy from measured build-side selectivity: sparse filtered builds use skip-block+binary tail+prefetch while dense builds keep wide skip/match masks"
compat: "Adds a reusable build-passing-count helper over validated join layout and auto-selects admitted sorted-merge flags in the benchmark without changing plan semantics or exactness; receipts refreshed at the new digest, 5/22 coverage and general_sota=false unchanged."
---

# Data-driven join strategy selection: low build selectivity chooses skip-block/binary-tail prefetch

## Summary

Motivation: from data/modeling, Q4 and Q14 promo joins filter a small
fraction of the sorted build side (quarter of orders; PROMO part prefix),
yet the benchmark admitted the same wide-skip/fused-match strategy used

for dense builds. For sparse build keys the probe skip loop dominates;
stopped skip blocks with a branchless binary tail and predicate prefetch
should reduce probe work.

This is a measured dynamic-specialization axis rather than a new query.

### Exploration 1 (accepted): skip-block/binary-tail/prefetch for sparse builds

- `aigen_join_count_build_passing` exposes the exact count of nonzero-key
  build rows passing declared predicates using the validated layout, reusable
  by admission/auto selection.
- The benchmark's ordered-input admission computes build selectivity
  (excluded from timed kernel work) and selects:
  - sparse (`2 * passing <= build.rows`): `match_mask=1`, `skip_mask=0`,
    `probe_skip_block=8`, `probe_skip_binary=1`, `match_prefetch=1`;
  - dense: the existing wide-skip/fused-skip-match/native path.
  - diagnostic env overrides `AIGEN_SKIP_BLOCK` / `AIGEN_JOIN_FUSED` preserve
    ablation control.
- Quick paired checks: Q4 SF1 8.26 -> 6.27 ms, SF2 16.82 -> 12.96 ms; Q14
  PROMO join SF1 6.63 -> 5.92 ms, SF2 13.13 -> 11.79 ms; exact answers
  unchanged. Q14 dense single-pass (all parts) stays on the fused path
  (12.7 ms vs 15.3 ms skip-block).

### Exploration 2 (rejected): data-driven threshold edge cases

- Blindly using skip-block for every sorted join regresses dense Q14
  single-pass by ~20%, so strategy selection must use build selectivity, not
  a single global flag. A 50% passing-row boundary separates measured sparse
  cases (Q4 ~3.6%, Q14 promo ~16.6%) from dense Q14 (100%); both sides remain
  admitted by exact validation.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: validated join layout and build predicates               |
| count nonzero build rows passing predicates (setup, untimed)    |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: sparse vs dense sorted-merge admission                   |
| sparse: skip block + binary tail + prefetch                     |
| dense: wide skip + fused skip/match + native target             |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact receipts and suite                                 |
| Q4/Q14 promo improved; Q14 dense unchanged; 5/22 bounded claim  |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                  | Change                                                        |
| ------------------------------------------------------- | ------------------------------------------------------------- |
| `include/aigen_join.h`, `src/aigen_join.c`              | `aigen_join_count_build_passing` over validated layout        |
| `src/aigen_join_bench.c`                                | Selectivity-driven ordered admission flags plus ablation envs |
| `tests/test_join.c`                                     | Verify build passing count on fixture                         |
| `docs/receipts/parquet-selectivity-refresh-2026-12-20/` | Refreshed read/write receipts and write grid                  |
| `docs/receipts/tpch-suite-selectivity-2026-12-20/`      | 12-scenario suite with data-driven join strategy              |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 12-scenario suite at the new source digest.

## Decision log

| Observation                                                         | Decision                                                                     |
| ------------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| Q4/Q14 promo build selectivity is ~3.6%/16.6%, probe skip dominates | Use skip-block=8 + binary tail + predicate prefetch for sparse builds        |
| Q14 dense all-part build regresses with skip-block (15.3 vs12.7 ms) | Gate strategy on measured build-passing fraction, not global flag            |
| `aigen_join_count_build_passing` reuses validated predicates        | Expose reusable selectivity helper for admission; setup excluded from timing |
| Dense/fused path and exactness unchanged                            | Keep auto admission fail-closed; receipts refreshed                          |

## Results

Paired quiet-eligible receipts at digest
`c4e09625b14f45765da3ba6d8cc245f31ca72b5dde5c9f8ccdc0b95a1f03016a`:

| Scenario           | sparse skip-block | prior fused | DuckDB    | new ratio | prior ratio |
| ------------------ | ----------------: | ----------: | --------: | --------: | ----------: |
| Q4 SF1             | 6.280 ms          | 8.225 ms    | 37.196 ms | 0.168846  | 0.224474    |
| Q4 SF2             | 12.906 ms         | 16.719 ms   | 71.604 ms | 0.180246  | 0.232082    |
| Q14 promo join SF1 | 5.881 ms          | 6.680 ms    | -         | -         | -           |
| Q14 promo join SF2 | 11.804 ms         | 13.096 ms   | -         | -         | -           |
| Q14 hybrid SF1     | 8.361 ms          | 9.106 ms    | 35.756 ms | 0.233842  | 0.250549    |
| Q14 hybrid SF2     | 17.245 ms         | 18.272 ms   | 73.906 ms | 0.233333  | 0.250689    |

Q4 improves 23.6%/22.8% and Q14 hybrid 8.2%/5.6%; dense Q14 single-pass
stays on the fused path.

The refreshed 12-scenario suite
(`docs/receipts/tpch-suite-selectivity-2026-12-20/`) has zero unresolved
items, five complete queries, geomean ratio 0.117502 (8.51x), 12 wins and

worst case 0.233842; geomean improves from 0.125003 and worst from 0.250689.

Refreshed Parquet receipts at the same digest: read 28.482/56.730 ms (ratios
0.234318/0.253946), write compare 122.802/249.062 ms (ratios
0.275274/0.274846), write grid turbo 122.31/249.02 ms vs scalar

138.93/283.19 ms at identical bytes inside the 5% budget. TPC-H coverage
remains 5/22; `general_sota` stays false.

## Remaining Unknowns

- Threshold is fixed at 50% after sparse/dense measurements; a measured
  cost curve across selectivity deciles could choose more finely.
- Q4/Q14 probe scans still load predicate columns for every row; compressed
  or block-pruned probe layouts remain future modeling work.
- TPC-H completeness remains 5 of 22; unmodified SQL parsing and full-suite
  coverage remain out of scope, so `general_sota` stays false.
