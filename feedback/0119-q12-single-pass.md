---
id: "0119"
title: "Q12 single-pass dual indicator SUMs: one lineitem scan replaces two shipmode passes"
status: done
priority: P1
area: [tpch, join, optimization, q12, data-modeling, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Optimize Q12 after 0118: remove the duplicated lineitem scan by encoding shipmode membership and 0/1 indicators, summing both modes per order in one pass and folding carried priority counts"
compat: "Changes Q12 lineitem binary columns (class plus mail/ship indicators), adds single-pass Q12 plan/default compare mode and preserves legacy pair mode for diagnostic A/B. Existing queries keep exactness; receipts refreshed at the new digest."
---

# Q12 single-pass dual indicator SUMs: one lineitem scan replaces two shipmode passes

## Summary

0118 ran two Q12 passes (MAIL and SHIP), each scanning 6M/12M lineitem rows
with sparse skip and RHS predicates. One pass with two 0/1 indicator SUMs uses
the existing multi-aggregate kernel and removes the duplicated scan.

### Exploration 1 (accepted): single pass with two indicator SUMs

- `scripts/export_tpch.py` Q12 lineitem now exposes `l_shipmode_class`
  (1=MAIL, 2=SHIP, 0=other), `l_mail_indicator` and `l_ship_indicator` (0/1
  f64), plus day-encoded ship/commit/receipt dates; Parquet keeps raw columns.
- `src/aigen_join_bench.c` pass 0 filters `l_shipmode_class >= 1`, applies the
  receiptdate bound and two date-order RHS predicates, SUMs both indicators per
  order and folds carried priority into four counts. Passes 1/2 remain as the
  legacy COUNT baseline for paired diagnostics.
- `scripts/compare_q12.py` defaults to single mode and checks all four counts
  against DuckDB standard Q12 SQL; pair mode is retained explicitly.
- Receipts improve from 52.279/102.484 ms to 33.276/66.833 ms: SF1 -36.3%,
  SF2 -34.8%, ratios 0.280927/0.284663 (3.56x/3.51x vs DuckDB), with exact
  counts 7391/11047/7387/11073 and 14796/22007/14753/22180.

### Exploration 2 (neutral): single-pass strategy sweep

Quick SF1 sweep on core 16: default sparse block32 generic/prefetch 34.86
ms; block16 34.62 ms, block64 35.06 ms, fused 34.62 ms, native 34.64 ms all
within ~1-2% noise; no-prefetch 37.25 ms (+7%); hash 62.87 ms

(+80%). Shared policy is unchanged and no additional admission flag is
added.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: Q12 two-pass baseline                                    |
| MAIL scan + SHIP scan; duplicated skip traversal                |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: data indicators and one admitted join pass               |
| class ge 1; SUM mail and ship indicators; priority carry        |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact single-pass receipts and bounded suite             |
| one scan; four counts; 20 scenarios; 9 complete queries         |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                             | Change                                                                   |
| -------------------------------------------------- | ------------------------------------------------------------------------ |
| `scripts/export_tpch.py`                           | Q12 lineitem shipmode class and mail/ship indicator columns              |
| `src/aigen_join_bench.c`                           | Q12 pass 0 dual-indicator plan/formatter; pass 1/2 legacy A/B            |
| `scripts/compare_q12.py`                           | Default single mode with exact DuckDB count checks; pair mode diagnostic |
| `docs/receipts/tpch-suite-q12-sp-2026-12-21/`      | Refreshed suite receipts including single-pass Q12                       |
| `docs/receipts/parquet-q12-sp-refresh-2026-12-21/` | Refreshed Parquet read/write/grid receipts at the same digest            |

## Verification gates

- Local/remote gates, md-lint, code-lint, mr-lint and changed-line coverage.

## Decision log

| Observation                                                              | Decision                                                           |
| ------------------------------------------------------------------------ | ------------------------------------------------------------------ |
| Two passes duplicate the 6M/12M lineitem skip scan                       | Encode shipmode indicators and sum both modes in one admitted pass |
| Single pass improves 52.279->33.276 ms SF1 and 102.484->66.833 ms SF2    | Promote single mode as Q12 default; keep pair mode for diagnostics |
| SF1 sweep shows block/native/fused within noise, no-prefetch/hash slower | Keep shared sparse block32 generic/prefetch policy unchanged       |
| Exact four counts verified for both scales with zero mismatches          | Q12 remains complete 9/22 bounded; geomean improves to 8.54x       |

## Results

Paired quiet-eligible receipts at digest
`486027dc7aef69a8e41abb2fe0a09645c1f4c6d5a0ee46f5c5e8107b41f9b1b3`:

| Scenario | ai-gen Q12 | DuckDB     | ratio    | MAIL high/low | SHIP high/low | groups  | object bytes |
| -------- | ---------: | ---------: | -------: | ------------: | ------------: | ------: | -----------: |
| SF1      | 33.276 ms  | 118.451 ms | 0.280927 | 7391 / 11047  | 7387 / 11073  | 681331  | 1936         |
| SF2      | 66.833 ms  | 234.780 ms | 0.284663 | 14796 / 22007 | 14753 / 22180 | 1365789 | 1936         |

The refreshed 20-scenario suite
(`docs/receipts/tpch-suite-q12-sp-2026-12-21/`) has zero unresolved items,
matching tree digest, nine complete queries

`[q1, q3, q4, q6, q10, q12, q14, q15, q19]`, geomean ratio 0.117085 (8.54x),
20 wins and worst case 0.284663 (Q12 SF2).

Refreshed Parquet receipts at the same digest: read 28.235/56.519 ms (ratios
0.230492/0.254823), eager 127.085/254.185 ms, write compare 137.091/260.835
ms (ratios 0.300403/0.287569), write grid turbo 126.23/253.46 ms

vs scalar 140.73/302.00 ms at identical bytes inside the 5% budget.
`general_sota` stays false.

## Remaining Unknowns

- Single-pass Q12 uses two indicator SUMs (two f64 columns) instead of a
  probe-gated kernel aggregate; a general probe-gated aggregate could reduce
  schema width further but is not needed for the measured win.
- Q12 is single-thread only; complete TPC-H coverage stays bounded at 9 of 22
  with `general_sota=false`.
