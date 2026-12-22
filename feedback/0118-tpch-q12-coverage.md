---
id: "0118"
title: "TPC-H coverage 8/22 -> 9/22: Q12 MAIL/SHIP passes with carried-priority line counts"
status: done
priority: P1
area: [tpch, join, coverage, q12, export, exactness, docs]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess remaining optimization space after 0117, extend complete TPC-H coverage with Q12 two shipmode passes and carried-priority counts, and enforce md-lint plus concise documentation across the repository"
compat: "Adds Q12 orders/lineitem exports, two-pass join plans and high/low count formatter, compare_q12 receipt tool, auto_plan/suite acceptance and tests; existing Q1/Q3/Q4/Q6/Q10/Q14/Q15/Q19 scenarios remain exact; reconciles docs/md-lint and branch hygiene. Complete coverage becomes 9/22 with general_sota=false; receipts refreshed at the new source digest."
---

# TPC-H coverage 8/22 -> 9/22: Q12 MAIL/SHIP passes with carried-priority line counts

## Summary

After 0117, single-thread join strategy is admission-driven and local
micro-headroom is narrow.

This round adds complete Q12: two shipmode passes (MAIL and SHIP) join
pre-1995 orders to date-ordered lineitems with
`l_receiptdate >= 1994-01-01`, count joined lineitems per order and fold by

carried order priority into high/low line counts checked against DuckDB.

### Exploration 1 (accepted): Q12 two-pass counts

- `scripts/export_tpch.py` adds Q12 orders/lineitem encodings and Parquet
  mirrors: orderdate days, first priority character, first shipmode character,
  and day-encoded ship/commit/receipt dates. The 1/2 priority prefixes and
  M/S shipmode prefixes match the TPC-H domains with the established
  first-character encoding convention.
- `src/aigen_join_bench.c` adds `--q12-pass 1|2` plans: build predicate
  `o_orderdate < 9131` (1995-01-01), probe predicates shipmode prefix,
  `l_receiptdate >= 8766` (1994-01-01), and both column-to-column date-order
  predicates (`l_commitdate < l_receiptdate`, `l_shipdate < l_commitdate`);
  `AIGEN_AGG_COUNT` counts matching lineitems per order, carried
  `o_orderpriority` folds groups into `high:low` counts.
- SF2 admits 1,365,789 passing order groups, so Q12 uses capacity 2097152
  instead of the 1M table shared by the other scenarios; the harness runner
  encodes this capacity explicitly and the receipt clears exact counts.
- `scripts/compare_q12.py` runs both MAIL/SHIP passes per visit and checks each
  high/low count pair against DuckDB's standard two-table Q12 SQL.
  `scripts/auto_plan.py` accepts `compare_q12`; tests and Makefile gates cover
  parser, pass mapping and standard SQL shape.
- A quick SF1 sweep kept the shared sparse RHS policy: block32 generic is
  25.6 ms per pass, block16 is a sub-2% tie, native is slower (27.1 ms), dense
  fused is within noise (25.8 ms), and hash is much slower (42.7 ms).

### Exploration 2 (accepted): repository docs and branch hygiene

- All Markdown documents now pass md-lint: added the previously omitted
  `0101` and `0102` notes to the Makefile doc set, fixed the long diagnostic
  graph in `0101`, replaced the stale `[suite TBD]` placeholder in `0100`, and
  considered both `feedback/README.md` narrative and the index table.
- Replaced the round-by-round narrative in `feedback/README.md` with a concise
  convention block plus the decision index; round details remain in their
  individual notes and receipts.
- Deleted all merged local branches and retained only `main` (remote already
  had only `origin/main`).

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0117 optimization headroom check                    |
| shared block policy tuned; structural work low-return           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q12 two-pass shipmode counts                       |
| date order; priority carry; exact high/low line counts          |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact receipts, docs and bounded suite                   |
| 20 scenarios; 9 complete queries; general_sota false            |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                        |
| ------------------------------------------------- | ------------------------------------------------------------- |
| `scripts/export_tpch.py`                          | Q12 orders/lineitem binary and Parquet exports                |
| `src/aigen_join_bench.c`                          | Q12 two-pass plans, query validation and count formatter      |
| `scripts/compare_q12.py`                          | Paired two-pass count comparison against standard Q12 SQL     |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Accept and validate `compare_q12` suite scenarios             |
| `tests/test_compare_q12.py`                       | Answer parser and standard-query guards                       |
| `docs/receipts/tpch-suite-q12-2026-12-21/`        | Refreshed suite receipts including Q12 SF1/SF2                |
| `docs/receipts/parquet-q12-refresh-2026-12-21/`   | Refreshed Parquet read/write/grid receipts at the same digest |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`, `make
  lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Every repository Markdown file checked by md-lint; only `main` remains.

## Decision log

| Observation                                                              | Decision                                                              |
| ------------------------------------------------------------------------ | --------------------------------------------------------------------- |
| Q12 needs high/low line counts per shipmode, not order revenue atoms     | Use AIGEN_AGG_COUNT plus carried priority fold in two shipmode passes |
| SF2 has 1,365,789 passing order groups                                   | Use Q12 capacity 2097152; document the larger harness table           |
| SF1 sweep keeps sparse RHS block32 generic; native/dense/hash do not win | Keep shared 0114/0117 policy unchanged                                |
| 20-scenario suite exact with Q12 at 2.3x DuckDB both scales              | Promote Q12 as ninth complete query; bounded 9/22 claim               |
| Docs had stale placeholders and a round-by-round index narrative         | Fix placeholders/omitted md-lint notes and condense the index         |
| All merged branches remained in local refs                               | Delete all non-main branches; keep only `main`                        |

## Results

Paired quiet-eligible receipts at digest
`5f376a17d94ef2db33b5431338925c9a06e60a145458a4e888b14209769fb3aa`:

| Scenario | ai-gen Q12 | DuckDB     | ratio    | MAIL high/low | SHIP high/low | groups  | object bytes |
| -------- | ---------: | ---------: | -------: | ------------: | ------------: | ------: | -----------: |
| SF1      | 52.279 ms  | 120.281 ms | 0.434642 | 7391 / 11047  | 7387 / 11073  | 681331  | 1904         |
| SF2      | 102.484 ms | 237.419 ms | 0.431660 | 14796 / 22007 | 14753 / 22180 | 1365789 | 1904         |

Per-pass medians are 26.153/26.103 ms SF1 and 51.335/51.213 ms SF2; every
pass matches its plan oracle and the standard SQL count pairs exactly.

The refreshed 20-scenario suite (`docs/receipts/tpch-suite-q12-2026-12-21/`)
has zero unresolved items, matching tree digest, nine complete queries
`[q1, q3, q4, q6, q10, q12, q14, q15, q19]`, geomean ratio 0.122075

(8.19x), 20 wins and worst case 0.434642 (Q12 SF1); the geomean increase
versus 0117 reflects adding the slower Q12 shape rather than old-scenario
regression.

Refreshed Parquet receipts at the same digest: read 28.533/57.760 ms (ratios
0.233419/0.253010), eager 127.287/260.593 ms, write compare 126.445/268.122
ms (ratios 0.282707/0.296065), write grid turbo 124.12/254.50 ms

vs scalar 139.64/291.47 ms at identical bytes inside the 5% budget (byte
ratios 1.027783/1.027797). TPC-H coverage moves from 8/22 to 9/22;
`general_sota` stays false.

## Remaining Unknowns

- Q12's two shipmode passes are mutually exclusive and summed; a future shape
  needing cross-pass aggregation would need row-level merge semantics.
- Q12 is single-thread only; four-thread Q4/Q10/Q12/Q14/Q15/Q19 remain future
  coverage work; complete TPC-H coverage stays bounded at 9 of 22 with
  `general_sota=false`.
