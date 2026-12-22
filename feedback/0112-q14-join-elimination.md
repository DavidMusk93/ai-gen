---
id: "0112"
title: "Q14 hybrid flow-total + promo-join via admitted PK/FK join elimination; predicate-load CSE rejected"
status: done
priority: P1
area: [tpch, q14, join, flow, join-elimination, data-modeling, exactness, methodology]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Eliminate the Q14 total-revenue join scan using admitted PK/FK equivalence and run only the PROMO-filtered join pass, while recording a predicate-load CSE negative"
compat: "Adds a Q14 flow plan and hybrid Q14 comparison (flow total + promo join) with setup-time PK/FK admission; carried-gate single-pass Q14 remains available, all exact atom and suite contracts stay, receipts refreshed at the new digest, 5/22 coverage and general_sota=false unchanged."
---

# Q14 hybrid flow-total + promo-join via admitted PK/FK join elimination; predicate-load CSE rejected

## Summary

Motivation: after 0111 Q14 is 12.698/25.501 ms (ratios 0.3495/0.3380) in one
gated sorted-merge pass, but it still scans all 6.0M/12.0M lineitem rows for
a total sum that does not depend on any part column.

Under TPC-H PK/FK semantics (`part.p_partkey` unique, every
`lineitem.l_partkey` present), the inner join preserves lineitem rows, so
total revenue is a single-table scan; only promo revenue needs the part

dimension filter.

### Exploration 1 (accepted): admitted join elimination plus promo-only join

- `aigen_flow_q14()` adds a generic one-group flow plan over existing
  AIGFLOW1 lineitem columns: shipdate bounds 9374..9404, sum
  `price_cents * (100 - discount_percent)` in exact scale-10000 atoms.
- `scripts/compare_q14.py` performs setup-time admission checks (partkey
  uniqueness and zero unmatched lineitems in the date range, excluded from
  timing) before using join elimination; timed ai-gen is the sum of one flow
  total scan and one PROMO-filtered sorted-merge join pass. Both answers are
  checked as exact atoms against DuckDB DECIMAL every round; the legacy
  single-pass gated plan remains available (`--promo 0|1` / default bench
  plan) for ablation and cases where extension columns are required.

### Exploration 2 (rejected): predicate-column load CSE in join codegen

- Reusing the first scalar predicate column load when consecutive probe
  predicates reference the same column (`l_shipdate` range) was implemented
  and measured at 12.85/25.46 ms versus 12.70/25.50 ms baseline, within noise
  and without a consistent gain. Reverted to keep the codegen simple.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: Q14 single-pass gated join baseline                      |
| one sorted-merge scan of 6M/12M lineitem rows                   |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: admitted PK/FK join elimination                          |
| flow total scan + PROMO-only join scan; exact atoms both sides  |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: hybrid evidence and coverage                             |
| total:promo exact; 12-scenario suite; 5/22 bounded claim        |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                                    | Change                                                                                         |
| ------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| `include/aigen_flow.h`, `src/aigen_flow_plan.c`, `src/aigen_flow_bench.c` | Q14 total-revenue flow plan and q14 bench mode                                                 |
| `scripts/compare_q14.py`                                                  | Setup-time PK/FK admission, hybrid flow-total + promo-join timing and exact total:promo checks |
| `tests/test_flow_kernel.c`                                                | Q14 flow plan exactness across strategies                                                      |
| `docs/receipts/parquet-total-join-refresh-2026-12-20/`                    | Refreshed read/write receipts and write grid                                                   |
| `docs/receipts/tpch-suite-total-join-2026-12-20/`                         | 12-scenario suite with hybrid Q14                                                              |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 12-scenario suite at the new source digest.

## Decision log

| Observation                                                                        | Decision                                                                         |
| ---------------------------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| Q14 total revenue does not read any part column and PK/FK join preserves rows      | Admit join elimination at compare setup; compute total with flow q14 plan        |
| Flow total ~2.3-2.7 ms plus promo join ~6.6-13.2 ms beats single join 12.7/25.5 ms | Adopt hybrid Q14 for suite receipts; keep gated single pass as fallback/ablation |
| PK/FK uniqueness/coverage admission fails                                          | Mark receipt ineligible rather than silently using invalid equivalence           |
| Predicate column load CSE gave no consistent gain                                  | Revert codegen change; record negative                                           |

## Results

Paired quiet-eligible receipts at digest
`24b8e4a40328a6e995c58586f0846c9505be2b226e718c5255dd8ae67d68663f`:

| Scenario | hybrid flow+promo | flow total | promo join | single-pass gated | DuckDB    | hybrid ratio |
| -------- | ----------------: | ---------: | ---------: | ----------------: | --------: | -----------: |
| SF1      | 9.106 ms          | 2.417 ms   | 6.680 ms   | 12.698 ms         | 36.344 ms | 0.250549     |
| SF2      | 18.272 ms         | 5.143 ms   | 13.096 ms  | 25.501 ms         | 72.889 ms | 0.250689     |

Hybrid Q14 is 28.3%/28.3% faster than the single-pass gated join while both
exact scale-10000 atoms still match DuckDB DECIMAL; PK/FK admission passed
on both scales.

The refreshed 12-scenario suite
(`docs/receipts/tpch-suite-total-join-2026-12-20/`) has zero unresolved
items, five complete queries, geomean ratio 0.125003 (8.00x), 12 wins and

worst case 0.250689; geomean improves from 0.131513 and worst from 0.349518.

Refreshed Parquet receipts at the same digest: read 28.307/56.567 ms (ratios
0.232870/0.254912), write compare 120.785/246.275 ms (ratios
0.272496/0.275018), write grid turbo 120.48/251.51 ms vs scalar

140.07/286.32 ms at identical bytes inside the 5% budget. TPC-H coverage
remains 5/22; `general_sota` stays false.

## Remaining Unknowns

- Promo join still scans all lineitem probe rows; range pruning or a
  shipdate-partitioned probe layout could target the remaining pass.
- Join elimination currently uses explicit PK/FK admission at compare setup;
  a generic catalog-driven optimizer could derive it inside ai-gen itself.
- TPC-H completeness remains 5 of 22; unmodified SQL parsing and full-suite
  coverage remain out of scope, so `general_sota` stays false.
