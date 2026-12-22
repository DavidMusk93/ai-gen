---
id: "0110"
title: "TPC-H coverage 4/22 -> 5/22: complete Q14 star join with exact revenue atoms, after rejecting Q12 two-pass join"
status: done
priority: P1
area: [tpch, join, coverage, q14, q12, export, exactness, methodology]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Assess remaining Parquet headroom from data/modeling, then expand complete TPC-H scenario coverage by adding Q14 with exact DECIMAL-aligned revenue atoms and rejecting the slower Q12 two-pass shape"
compat: "Adds Q14 export options, join benchmark plan, compare_q14 receipt tool, auto_plan suite acceptance and deterministic clustered export tie-break; existing Q1/Q3/Q4/Q6 scenarios, Parquet receipts, 4-of-22->5-of-22 bounded claim and general_sota=false remain explicit. Receipts refreshed at the new source digest."
---

# TPC-H coverage 4/22 -> 5/22: complete Q14 star join with exact revenue atoms, after rejecting Q12 two-pass join

## Summary

Motivation: before extending coverage, we re-assessed the Parquet vertical
slice from data and modeling.

Write turbo is at 120.8/255.3 ms with compressed bytes fixed inside the 5%
budget; the compressor table-clear variants explored in 0109 all lost; read
is at 28.3/56.8 ms where the 11.95M-op price plan takes ~15-16 ms

sequential full materialization and selective dependency closure lost badly
(117-183 ms).

Remaining Parquet gains require redesigning the plan
format/compressed-domain filtering or match/probe structure, with poor
return relative to coverage.

We therefore expanded the TPC-H suite instead, starting with another join
shape as flagged by feedback 0102.

### Exploration 1 (rejected): Q12 two-pass filtered join

- Exported Q12 orders/lineitem datasets and added 5 probe predicates
  (shipmode equality, two column-to-column date-order comparisons, receipt-year
  range), temporarily raising the predicate bound to 8.
- Discovered a real export bug: clustered multi-column binary exports ordered
  each column query by the non-unique cluster key only, so duplicate-key rows
  could permute differently across columns. Fixed `export_tpch.py` to order by
  `key, rowid`; re-exported and verified exact Q12 answers against DuckDB.
- Q12 has no build-side order filter and needs two shipmode-filtered join passes
  (MAIL, SHIP): single kernel 48.2 ms SF1, two passes ~96 ms versus DuckDB
  48.2 ms (ratio ~2.0). Rejected and reverted Q12 bench/export options and
  restored `AIGEN_MAX_PREDICATES=4`; the deterministic rowid export fix stays.

### Exploration 2 (accepted): complete TPC-H Q14 star join

- `scripts/export_tpch.py` adds Q14 part/lineitem exports:
  `q14_part(p_partkey, p_promo)` where `p_promo` is the ASCII prefix char of
  `p_type` (P for PROMO in the TPC-H domain), sorted by partkey; and
  `q14_lineitem(l_partkey, l_shipdate, l_extendedprice, l_discount)` sorted by
  partkey with `rowid` tie-break, with price stored as cents and discount as
  percent so `price * (100 - percent)` equals extendedprice*(1-discount)
  scaled by 10000 in exact integer-valued f64 atoms. Parquet mirrors keep raw
  part type and original price/discount doubles for exact DuckDB DECIMAL
  arithmetic.
- `src/aigen_join_bench.c` adds a generic Q14 plan: build key `p_partkey` with
  optional `p_promo = 'P'` build predicate for promo-only revenue, probe key
  `l_partkey`, two scalar i32 shipdate predicates 9374..9404 (1995-09-01 to
  1995-10-01), SUM expression `l_extendedprice * (100 - l_discount)`, and a
  formatter that folds part-keyed group sums into exact revenue atoms. Both
  sorted-merge arms admit match_mask/skip_mask because probe predicates are
  scalar i32 constants.
- `scripts/compare_q14.py` pairs two ai-gen join kernels (all parts for total
  revenue, PROMO build filter for promo revenue) against one DuckDB query
  using exact DECIMAL (15,2)*(1-DECIMAL(4,2)); both exact atom sums and the
  final percentage must match. `scripts/auto_plan.py` and
  `tests/test_auto_plan.py` accept and validate `compare_q14` with
  `answer_checked_against_duckdb`.
- Extensibility: query-specific export columns are additive CLI flags; join
  bench query plans are self-contained; compare script follows the existing
  host-quiet/alternating-paired receipt schema and exactness contract.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: Parquet headroom assessment                              |
| full price plan + compressor table negatives -> coverage pivot  |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H join coverage exploration                          |
| Q12 two-pass rejected; Q14 part/lineitem star join accepted     |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact coverage evidence                                  |
| DECIMAL atoms; sorted merge; suite 4/22 -> 5/22                 |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                                         |
| ------------------------------------------------- | ------------------------------------------------------------------------------ |
| `scripts/export_tpch.py`                          | Q14 part/lineitem exports; deterministic `key,rowid` clustered export ordering |
| `src/aigen_join_bench.c`                          | Q14 plan, `--promo` option and exact atom formatter                            |
| `scripts/compare_q14.py`                          | Paired Q14 DuckDB comparison with exact DECIMAL atom checks                    |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Accept and validate `compare_q14` receipts                                     |
| `docs/receipts/parquet-q14-refresh-2026-12-20/`   | Refreshed read/write receipts and write grid                                   |
| `docs/receipts/tpch-suite-q14-2026-12-20/`        | 12-scenario suite, 5 complete TPC-H queries                                    |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 12-scenario suite at the new source digest.

## Decision log

| Observation                                                                                | Decision                                                                         |
| ------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------- |
| Parquet write/read micro headroom is structural; 0109 selective/tables all lost            | Pivot to extending actual TPC-H scenario coverage                                |
| Q12 needs two shipmode join passes (~96 ms vs DuckDB 48 ms)                                | Reject Q12 shape; revert its bench/export additions; record negative             |
| Clustered multi-column export tie order was nondeterministic                               | Order by non-unique cluster key plus `rowid`; validate binary/data alignment     |
| Q14 sorted-merge totals 12.65 ms + promo 6.65 ms vs DuckDB ~35 ms with exact DECIMAL atoms | Adopt Q14 as fifth complete TPC-H query                                          |
| Suite coverage becomes 5/22 complete queries                                               | Refresh 12-scenario suite; keep bounded-specialized-suite and general_sota=false |

## Results

Paired quiet-eligible receipts at digest
`1e8a1e0b42824962cad591d118858ea8d20edc8b09df222b3e048e0dec9f0288`:

| Scenario | ai-gen Q14 | DuckDB    | ratio    | promo atoms       | total atoms        | promo %   |
| -------- | ---------: | --------: | -------: | ----------------: | -----------------: | --------: |
| SF1      | 19.242 ms  | 35.471 ms | 0.542479 | 4,524,288,052,301 | 27,619,493,282,271 | 16.380779 |
| SF2      | 38.224 ms  | 74.499 ms | 0.513073 | 9,080,140,193,739 | 54,692,828,770,491 | 16.602067 |

Q14 revenue atoms match DuckDB exact DECIMAL arithmetic on both scales
(`compare-q14-sf1/2.json`); the two admitted sorted-merge passes are
12.67/6.65 ms SF1 and 25.04/13.21 ms SF2 (total/promo).

The refreshed 12-scenario suite (`docs/receipts/tpch-suite-q14-2026-12-20/`)
has zero unresolved items, matching tree digest, five complete queries
`[q1, q3, q4, q6, q14]`, geomean ratio 0.140884 (7.10x), 12 wins and

worst case 0.542479 (Q14 SF1); the geomean increase versus 0109 reflects
adding the slower-star-join Q14 scenarios rather than regression.

Refreshed Parquet receipts at the same digest: read 28.332/56.788 ms (ratios
0.233615/0.255538), write compare 131.241/252.777 ms (ratios
0.286309/0.281585), write grid turbo 129.74/260.13 ms vs scalar

145.92/292.51 ms at identical bytes inside the 5% budget. TPC-H coverage
moves from 4/22 to 5/22; `general_sota` stays false.

## Remaining Unknowns

- Parquet remaining gains require plan-format or compressed-domain filtering
  redesign; current 28.3/56.8 ms read and 120.8/255.3 ms write stand.
- Q14 uses two join passes (total and promo); a single-pass conditional
  build-side expression would remove the second probe scan but needs new
  kernel aggregate semantics.
- TPC-H completeness becomes 5 of 22; unmodified SQL parsing and full-suite
  coverage remain out of scope, so `general_sota` stays false.
