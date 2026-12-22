# Q2 argmin closure model

`Q2ArgminClosure.tla` checks the export-and-format projection for TPC-H Q2
over four suppliers, three parts and seven raw partsupp pairs.

Export applies the size-15 and BRASS part filter, the European supplier
restriction, the per-part minimum supplycost argmin with tie preservation
and a deterministic winner key.

The generic COUNT keeps winner rows and the formatter emits the top-100
ordered by supplier account balance descending, nation name, supplier name
and part key, with account-balance cents and packed

name/nation/manufacturer ranks carried on the build side.

`Q2ArgminClosure.cfg` passes `TypeOK`, `OutputExact` and `TwoWinners`.

The six mutation configurations fail `OutputExact`:
`Q2ArgminClosure-drop-type.cfg` admits a non-BRASS part,
`Q2ArgminClosure-drop-size.cfg` admits a non-size-15 part,

`Q2ArgminClosure-non-europe.cfg` lets a non-European supplier win,
`Q2ArgminClosure-pick-max.cfg` picks the maximum instead of minimum cost,
`Q2ArgminClosure-keep-first-tie.cfg` drops a tied minimum winner, and

`Q2ArgminClosure-sort-wrong.cfg` breaks the output order. The positive
configuration is rerun after mutation checks.

```text
graph: flat
[raw part/supplier/nation/region/partsupp rows]
                |
                v
[export size-15 BRASS filter + Europe argmin with ties + winner keys]
                |
                v
[winner build with acctbal cents and packed name/nation/part ranks]
                |
                v
[generic COUNT + exact top-100 formatter]
                |
  [filter / Europe / argmax / tie / sort mutation -> counterexample]
```

This is a bounded closure projection, not a proof of Parquet parsing, LLVM
codegen, production-scale cardinalities or performance.

`scope.json` maps Export and Format to `scripts/export_tpch.py`,
`src/aigen_join_bench.c` and `scripts/compare_q2.py`; real-code exactness is
checked by the Q2 comparison receipts.

The model was checked with `tla-ts` 0.0.24 (`tla` CLI, TLC2 rev `tla-ts`);
`tlc-results.txt` records normalized outcomes.

```sh
cd docs/models/q2-argmin-closure
tla -config Q2ArgminClosure.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-drop-type.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-drop-size.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-non-europe.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-pick-max.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-keep-first-tie.cfg Q2ArgminClosure.tla
tla -config Q2ArgminClosure-sort-wrong.cfg Q2ArgminClosure.tla
```
