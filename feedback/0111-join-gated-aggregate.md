---
id: "0111"
title: "TPC-H Q14 single-pass carried-gate aggregates: generic join gate over build columns"
status: done
priority: P1
area: [tpch, join, q14, codegen, aggregate, exactness, methodology]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Eliminate Q14's second probe scan by gating a SUM aggregate on a carried build dimension attribute inside the existing sorted-merge kernel"
compat: "Adds optional gate_column/gate_op/gate_value to aigen_aggregate, resolved against build carried columns in the join layout; ungated plans and all existing queries keep identical behavior. Q14 legacy two-pass remains selectable with --promo 0|1 for ablation; receipts refreshed at the new digest, 5/22 complete coverage and general_sota=false unchanged."
---

# TPC-H Q14 single-pass carried-gate aggregates: generic join gate over build columns

## Summary

Motivation: Q14 was the weakest suite scenario at ratios 0.542479/0.513073
because it ran two sorted-merge joins: one all-parts pass for total revenue
and one PROMO-filtered pass for promo revenue.

Both passes scan the same 6.0M/12.0M lineitem probe rows; the second pass
costs a full extra probe scan for a single conditional sum.

### Exploration 1 (accepted): carried-column gate on SUM aggregates

- `aigen_aggregate` gains optional `gate_column`, `gate_op` and `gate_value`.
  During join validation the gate name resolves to a build carried column
  index (`layout.aggregate_gate_carried`); only `AIGEN_AGG_SUM` gates are
  admitted because COUNT shares the group count and AVG would need a separate
  gated denominator. All five `aigen_comparison` operators are supported.
- Sorted-merge `emit_aggregate_row` and all three hash/batched probe aggregate
  sites apply a branchless `select(gate_holds, value, 0.0)` before adding to
  the group sum. Reference join validation applies the same carried-value
  comparison so oracle and kernel agree.
- Q14 single-pass plan carries `p_promo` from the part build row, aggregates
  `SUM(revenue)` ungated for total and `SUM(revenue)` gated by
  `p_promo == 'P'` for promo in one probe scan; the formatter folds both group
  sums into `total:promo` exact atoms. `compare_q14.py` runs one join kernel
  per visit and checks both atom sums exactly against DuckDB DECIMAL.
- Legacy two-pass remains available (`--promo 0|1`) as an ablation control;
  SF1 measurement: total pass 12.67 ms + promo pass 6.65 ms = 19.32 ms versus
  single-pass 12.74 ms (gate overhead only ~0.07 ms over total-only pass).

### Exploration 2 (rejected): gating COUNT/AVG or implicit gate keys

- Gating COUNT is refused because the plan has one shared group count; AVG
  would divide by the ungated count. Gate columns must resolve to declared
  carried build columns (i32); missing/wrong gate names fail validation.
- This preserves existing count semantics and forces callers to carry the
  dimension attribute explicitly, keeping the kernel contract auditable.

### Extensibility

- Gate comparison is generic (`LE/LT/GE/GT/EQ`) over any build carried i32
  dimension attribute, not Q14-specific. Future star joins can express
  conditional sums from one probe scan without new kernel entry points.
- `tests/test_join.c` covers reference gated sum, carried-index resolution,
  zero on non-matching groups and refusals for missing gate columns and gated
  COUNT; generated codegen paths are exercised by Q14 receipts and join gates.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: Q14 two-pass baseline                                    |
| total join scan + promo filtered scan = 2x probe reads          |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: carried-gate aggregate                                   |
| build carries p_promo; SUM gated by carried comparison          |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: one-pass exact evidence                                  |
| total:promo atoms in one scan; DuckDB DECIMAL exact check       |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                             | Change                                                                             |
| -------------------------------------------------- | ---------------------------------------------------------------------------------- |
| `include/aigen.h`, `include/aigen_join.h`          | Aggregate gate fields and layout carried-index mapping                             |
| `src/aigen_join.c`                                 | Gate validation, carried index resolution and reference accumulation               |
| `src/aigen_join_codegen.c`                         | Branchless gate select helper across all probe aggregate paths                     |
| `src/aigen_join_bench.c`, `scripts/compare_q14.py` | Single-pass Q14 plan/format and exact total:promo comparison; legacy ablation flag |
| `tests/test_join.c`                                | Gated sum reference/validation coverage and refusals                               |
| `docs/receipts/parquet-gate-refresh-2026-12-20/`   | Refreshed read/write receipts and write grid                                       |
| `docs/receipts/tpch-suite-gate-2026-12-20/`        | 12-scenario suite with single-pass Q14                                             |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 12-scenario suite at the new source digest.

## Decision log

| Observation                                                                         | Decision                                                                  |
| ----------------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| Q14 two-pass spends 6.65 ms SF1 (13.21 ms SF2) on a second probe scan for promo sum | Add generic carried-dimension gate to SUM aggregates                      |
| Gate adds only ~0.07 ms over the total-only pass at SF1                             | Adopt Q14 single pass; keep two-pass as ablation                          |
| COUNT/AVG gating semantics conflict with shared group count                         | Refuse gates on non-SUM aggregates; require declared carried build column |
| Exact total:promo atoms still match DuckDB DECIMAL                                  | Keep exactness contract and single-pass receipt schema                    |

## Results

Paired quiet-eligible receipts at digest
`f9f03c64109c1090b9487eab36aa0c20e21af32c256a5b7ead79e85f10f4c453`:

| Scenario | single-pass gated Q14 | two-pass (0109/0110) | DuckDB    | single ratio | promo/total atoms                      |
| -------- | --------------------: | -------------------: | --------: | -----------: | -------------------------------------- |
| SF1      | 12.698 ms             | 19.242 ms            | 36.330 ms | 0.349518     | 4,524,288,052,301 / 27,619,493,282,271 |
| SF2      | 25.501 ms             | 38.224 ms            | 75.442 ms | 0.338024     | 9,080,140,193,739 / 54,692,828,770,491 |

Single-pass gated Q14 is 34.0%/33.3% faster than the two-pass baseline while
both exact scale-10000 atom sums still match DuckDB DECIMAL on every round.

The refreshed 12-scenario suite
(`docs/receipts/tpch-suite-gate-2026-12-20/`) has zero unresolved items,
five complete queries, geomean ratio 0.131513 (7.60x), 12 wins and worst

case 0.349518 (Q14 SF1); the geomean improves from 0.140884 and worst from
0.542479.

Refreshed Parquet receipts at the same digest: read 28.388/56.694 ms (ratios
0.233280/0.254660), write compare 122.621/253.911 ms (ratios
0.274717/0.279467), write grid turbo 121.10/257.41 ms vs scalar

137.70/284.08 ms at identical bytes inside the 5% budget. TPC-H coverage
remains 5/22; `general_sota` stays false.

## Remaining Unknowns

- Q14 single pass still scans all lineitem probe keys and shipdate columns;
  further gains would need narrower probe layout or predicate evaluation that
  avoids loading shipdate for non-matching keys, with paired evidence.
- Gated aggregates cover build carried dimensions; probe-side conditional
  aggregates (e.g. grouped CASE over probe attributes) remain future work.
- TPC-H completeness remains 5 of 22; unmodified SQL parsing and full-suite
  coverage are out of scope, so `general_sota` stays false.
