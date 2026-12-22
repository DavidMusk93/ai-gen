# Q20 threshold closure model

`Q20ThresholdClosure.tla` checks the export-and-count projection for TPC-H
Q20 over five suppliers, three parts and five raw partsupp pairs.

Export applies the `forest%` part filter, the 1994 lineitem quantity window,
the exact `200*ps_availqty > sum(quantity cents)` strict threshold, the
distinct supplier membership closure and the Canadian probe filter.

Count joins those supplier keys to the Canadian supplier build side and the
formatter emits qualifying suppliers ordered by supplier-name rank, with the
address rank carried beside it.

`Q20ThresholdClosure.cfg` passes `TypeOK`, `OutputExact`,
`ProbeKeysAreCanada` and `TwoQualifyingSuppliers`.

The mutation configurations fail their named invariants:
`Q20ThresholdClosure-drop-forest.cfg` admits a non-forest part and violates
`OutputExact`; `Q20ThresholdClosure-threshold-ge.cfg` turns the strict

boundary into `>=` and violates `OutputExact`;
`Q20ThresholdClosure-include-1995.cfg` includes 1995 quantities in the
threshold sum and violates `OutputExact`;

`Q20ThresholdClosure-drop-canada.cfg` exports a non-Canadian probe key and
violates `ProbeKeysAreCanada`. The positive configuration is rerun after
mutation checks.

```text
graph: flat
[raw part/supplier/nation/partsupp/lineitem rows]
                |
                v
[export forest part + 1994 quantity + exact strict threshold + distinct Canada keys]
                |
                v
[Canadian supplier build with name/address ranks + generic COUNT]
                |
                v
[formatter name-rank:address-rank ordered by supplier name]
                |
  [forest / threshold-equality / year / Canada mutation -> counterexample]
```

This is a bounded closure projection, not a proof of Parquet parsing, LLVM
codegen, production-scale cardinalities or performance.

`scope.json` maps Export and Count to `scripts/export_tpch.py`,
`src/aigen_join_bench.c` and `scripts/compare_q20.py`; real-code exactness
is checked by the Q20 comparison receipts.

The model was checked with `tla-ts` 0.0.24 (`tla` CLI, TLC2 rev `tla-ts`);
`tlc-results.txt` records normalized outcomes.

```sh
cd docs/models/q20-threshold-closure
tla -config Q20ThresholdClosure.cfg Q20ThresholdClosure.tla
tla -config Q20ThresholdClosure-drop-forest.cfg Q20ThresholdClosure.tla
tla -config Q20ThresholdClosure-threshold-ge.cfg Q20ThresholdClosure.tla
tla -config Q20ThresholdClosure-include-1995.cfg Q20ThresholdClosure.tla
tla -config Q20ThresholdClosure-drop-canada.cfg Q20ThresholdClosure.tla
```
