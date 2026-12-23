---
id: "0141"
title: "Native full-chain M2: generic project node and Q20/Q21 plan-driven JIT"
status: done
priority: P1
area: [fullchain, relational, jit, q20, q21, group, semi-join, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Extend the native plan-driven full-chain engine to Q20/Q21 with exact answers, generic operators and faster raw-input duels than DuckDB at SF1/SF2"
compat: "Adds AIGEN_REL_NODE_PROJECT, Q20/Q21 declarative plans, comparator SQL and fixture tests; extends the same generic codegen with no query-name branch. Root source digest changes again and refreshes suite/Parquet receipts."
---

# Native full-chain M2: generic project node and Q20/Q21 plan-driven JIT

## Summary

M2 extends the generic relational engine to the two multi-table closure
queries requested after Q2:

- `AIGEN_REL_NODE_PROJECT` adds generic column/expression projection for
  reference, LLVM kernel and lane dispatch.
- Q20 is expressed with scan filters, six hash joins, composite
  `(l_partkey, l_suppkey)` grouping, a post-group HAVING filter, a semi join,
  projection and order-by top-N.
- Q21 is expressed with late-line and multi-supplier lineitem groups,
  composite order joins, orders status filter, Saudi supplier filter,
  grouped late-count sum, supplier join and top-100.
- No query-specific C loop or branch was added to the code generator.

At SF1/SF2, Q20 lands at 0.508317x/0.491205x and Q21 at
0.681780x/0.704151x of DuckDB time; full-chain timed windows are exact
against both the generic C reference and DuckDB, all four receipts eligible.

Q2 receipts were regenerated at the same source digest
(0.542569x/0.474539x).

### Exploration 1 (accepted): generic project node

- `include/aigen_rel.h`, `src/aigen_rel.c`: finalize validates project
  expressions over the input schema, supports fixed integer/float expressions
  and column slices, and rejects string expressions that are not columns;
  reference runner copies slices or evaluates typed expressions.
- `src/aigen_rel_codegen.c`: emits `rel_project_N` kernels; column outputs
  copy slices/values, arithmetic outputs store exact typed results.
- `src/aigen_rel_lane.c`: allocates projected output tables with inherited
  string bases and dispatches the kernel.
- `tests/test_rel.c` and `tests/test_rel_kernel.c` exercise projection
  reordering, string slices and expression evaluation; Q20 uses it to drop
  `s_suppkey` before ordering.

### Exploration 2 (accepted): Q20 declarative plan

`src/aigen_rel_tpch.c` builds Q20 from existing operators plus `PROJECT`:

- filter `nation` on `n_name = 'CANADA'`, join `supplier` on `s_nationkey`
- filter `part` on `p_name STARTS 'forest'`, join `partsupp` on
  `ps_partkey`, join Canadian suppliers on `ps_suppkey`
- filter `lineitem` on `l_shipdate` in `[1994-01-01, 1995-01-01)`, join
  composite `(l_partkey, l_suppkey)` pairs
- group `SUM(l_quantity)` by `(l_partkey, l_suppkey, ps_availqty)`, filter
  `ps_availqty * 200 > sum_qty`, semi join suppliers, project
  `(s_name, s_address)`, order by `s_name` and sink

The integer HAVING rewrite `availqty * 200 > sum_cents` is exact for
`DECIMAL(15,2)` quantities.

### Exploration 3 (accepted): Q21 grouped closure plan

Q21 avoids correlated non-equi join residuals by using two generic groups:

- late lines filtered by `l_receiptdate > l_commitdate`, grouped by
  `l_orderkey` with `COUNT(*)`, `MIN`/`MAX(l_suppkey)`, keeping orders where
  all late lines share one supplier
- full lineitem grouped by `l_orderkey` with `MIN`/`MAX(l_suppkey)`, keeping
  orders with at least two suppliers
- join both order sets, join `orders` filtered `o_orderstatus = 'F'`, join
  Saudi Arabian suppliers on the unique late supplier
- group `SUM(late_count)` by supplier key, join `s_name`, top-100 by
  `(numwait DESC, s_name)` and sink

`tests/test_rel_kernel.c` replays a 12-row fixture covering status `O`,
single-supplier, multi-late-supplier, duplicate late lines and two Saudi
suppliers; Q20 and Q21 fixture outputs match the reference oracle.

## Architecture / Flow

```text
+-------------------------------------+
| layer: generic relational plan      |
| scan/filter/project/join/group/topn |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: LLVM-C kernels via jitkit    |
| no query-name branch                |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: raw TSV full-chain receipts  |
| Q2/Q20/Q21 SF1+SF2 exact + eligible |
+-------------------------------------+
```

## Code and receipt targets

| Target                                                       | Change                                             |
| ------------------------------------------------------------ | -------------------------------------------------- |
| `include/aigen_rel.h`, `src/aigen_rel.c`                     | Generic PROJECT node, validation and reference     |
| `src/aigen_rel_codegen.c`, `src/aigen_rel_lane.c`            | Project kernel codegen, lookup and dispatch        |
| `src/aigen_rel_tpch.c`, `include/aigen_rel_tpch.h`           | Declarative Q20/Q21 plans over raw mirrors         |
| `src/aigen_rel_bench.c`                                      | Query dispatch for q2/q20/q21                      |
| `scripts/compare_rel_tpch.py`                                | Standard Q20/Q21 SQL, raw table sets and exactness |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`                | Project reference and Q20/Q21 fixture kernel gates |
| `docs/receipts/native-fullchain-2026-12-23/`                 | Q2/Q20/Q21 SF1/SF2 receipts and manifests          |
| `docs/native-fullchain.md`, `README.md`, `docs/fair-tpch.md` | Updated native results and links                   |

## Verification gates

- `make test` (local): raw source/sink, projection reference and all prior
  suites pass.
- Remote LLVM lane: `build/test_rel_kernel` passes Q2/Q20/Q21 and operator
  fixtures for generic and native targets against the reference oracle.
- Remote comparator guards: `tests/test_compare_rel_tpch.py` passes.
- Paired full-chain receipts: 11 alternating rounds at SF1/SF2, exact rows
  against DuckDB and the reference oracle, relMAD <= 0.10 and quiet-verified.
- Refreshed all 46 TPC-H suite receipts and Parquet read/write receipts at
  the M2 source digest
  `34e3c7a4f649bfc457715415cd4d89702262fa264cab323300a6b1249c157b5b`.
- Refreshed suite summary: 46 scenarios, 22 distinct queries, 2 scales,
  0 unresolved, 46 wins, worst 0.402493, geometric mean 0.029820 (33.53x),
  `next_action=terminal`, claim `general-tpch-sota`.
- Refreshed Parquet ratios: read 0.232859/0.252950, write
  0.283180/0.290864 with `adaptive_mixed_turbo` carried.
- Documents and public tree: `make lint-docs`, `check-public-tree.py`,
  `git diff --check`.

## Results

| Query | Scale | ai-gen      | DuckDB      | Ratio    | Speedup | relMAD (ai / duck) | Answer rows | Exact |
| ----- | ----- | ----------: | ----------: | -------: | ------: | ------------------ | ----------: | ----- |
| Q2    | SF1   | 92.035 ms   | 169.629 ms  | 0.542569 | 1.843x  | 0.00198 / 0.01341  | 100         | true  |
| Q2    | SF2   | 158.175 ms  | 333.323 ms  | 0.474539 | 2.107x  | 0.00178 / 0.01922  | 100         | true  |
| Q20   | SF1   | 620.575 ms  | 1220.844 ms | 0.508317 | 1.967x  | 0.00132 / 0.00530  | 186         | true  |
| Q20   | SF2   | 1257.878 ms | 2560.801 ms | 0.491205 | 2.036x  | 0.00306 / 0.01549  | 367         | true  |
| Q21   | SF1   | 1002.417 ms | 1470.294 ms | 0.681780 | 1.467x  | 0.00472 / 0.00461  | 100         | true  |
| Q21   | SF2   | 2114.742 ms | 3003.249 ms | 0.704151 | 1.420x  | 0.00261 / 0.00966  | 100         | true  |

Timed windows include JIT preparation (29-34 ms), raw parse plus relational
pipeline (63-2081 ms) and sink write (0.11-0.16 ms).

## Decision log

| Observation                                                         | Decision                                                      |
| ------------------------------------------------------------------- | ------------------------------------------------------------- |
| Q20 needs dropping join keys before output                          | Add generic `PROJECT` node with slice-safe column copy        |
| Q20 HAVING compares integer availqty against summed DECIMAL cents   | Rewrite exactly as `availqty * 200 > sum_cents`               |
| Q21 correlated non-equi EXISTS/NOT EXISTS are expressible as groups | Build late/multi order groups with MIN/MAX and late COUNT     |
| Q21 supplier names are unique keys in TPC-H                         | Group by supplier key then join `s_name` for exact SQL output |
| All six full-chain receipts beat DuckDB with compile included       | Keep opt_level=0 and identical raw-input protocol             |

## Remaining Unknowns

- The remaining 19 TPC-H shapes and Parquet source/sink reuse are M3 work.
- Q21 is 1.42x-1.47x faster; its full-lineitem group and late-line filter
  dominate execution, and dense-domain or batched group kernels are future
  candidates.
- Q21 groups by supplier key under the TPC-H uniqueness of `s_name`; a
  duplicate-name dataset would need a string-keyed group path or explicit
  name group key.
- Group output tables currently allocate up to input row capacity; bounded
  growth would reduce memory for large group inputs.
