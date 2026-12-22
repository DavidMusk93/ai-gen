# Q21 late-delivery closure model

`Q21LateClosure.tla` checks the export-and-count projection for TPC-H Q21
over five orders, three suppliers and ten raw lineitem rows.

Export applies the order-status `F` filter, the correlated EXISTS
different-supplier check, the NOT EXISTS other-late-supplier uniqueness
check and the Saudi supplier filter, emitting one probe row per qualifying

late lineitem row. Count joins those rows to the Saudi supplier build side
and must equal the standard SQL count per supplier, including two qualifying
late rows from the same supplier.

`Q21LateClosure.cfg` passes `TypeOK`, `LateClosureExact`, `SaudiOnlyProbe`
and `DuplicateLateRowsCounted`.

The mutation configurations fail their named invariants:
`Q21LateClosure-drop-late-uniqueness.cfg` admits orders with another late
supplier and violates `LateClosureExact`; `Q21LateClosure-drop-exists.cfg`

drops the different-supplier EXISTS check and violates `LateClosureExact`;
`Q21LateClosure-drop-nation.cfg` exports a non-Saudi probe key and violates
`SaudiOnlyProbe`; `Q21LateClosure-drop-status.cfg` admits non-`F`

orders and violates `LateClosureExact`. The positive configuration is rerun
after mutation checks.

```text
graph: flat
[raw lineitem/orders/supplier/nation rows]
                |
                v
[export F-status + supplier EXISTS + unique late supplier + Saudi filter]
                |
                v
[generic sorted-merge COUNT per supplier + top-100 formatter]
                |
  [late-uniqueness / exists / nation / status mutation -> counterexample]
```

This is a bounded closure projection, not a proof of Parquet parsing, LLVM
codegen, production-scale cardinalities or performance.

`scope.json` maps Export and Count to `scripts/export_tpch.py`,
`src/aigen_join_bench.c` and `scripts/compare_q21.py`; real-code exactness
is checked by the Q21 comparison receipts.

The model was checked with `tla-ts` 0.0.24 (`tla` CLI, TLC2 rev `tla-ts`);
`tlc-results.txt` records normalized outcomes.

```sh
cd docs/models/q21-late-closure
tla -config Q21LateClosure.cfg Q21LateClosure.tla
tla -config Q21LateClosure-drop-late-uniqueness.cfg Q21LateClosure.tla
tla -config Q21LateClosure-drop-exists.cfg Q21LateClosure.tla
tla -config Q21LateClosure-drop-nation.cfg Q21LateClosure.tla
tla -config Q21LateClosure-drop-status.cfg Q21LateClosure.tla
```
