# Q16 distinct closure model

`Q16Distinct.tla` checks the export-and-count projection for TPC-H Q16 over
four parts, two suppliers, two groups and five raw part-supplier pairs.

Export applies the part filter, the bad-supplier anti-join and distinct
`(group, supplier)` pair deduplication; Count must equal the standard SQL
distinct supplier count for each qualifying group.

`Q16Distinct.cfg` passes `TypeOK`, `DistinctExact`, `QualifyingGroups` and
`ExportedKeysValid`.

The mutation configurations fail their named invariants:
`Q16Distinct-pairs.cfg` counts duplicate pairs instead of distinct suppliers
and violates `DistinctExact`; `Q16Distinct-badsupplier.cfg` admits a bad

supplier and violates `ExportedKeysValid`; `Q16Distinct-filter.cfg` drops
the part filter and adds a non-qualifying group, violating `DistinctExact`.
The positive configuration is rerun after mutation checks.

```text
graph: flat
[raw part/supplier/partsupp rows]
                |
                v
[export filters + bad-supplier anti-join + distinct group/supplier pairs]
                |
                v
[generic sorted-merge COUNT per brand/type/size group]
                |
        [pair-count / bad-supplier / filter mutation -> counterexample]
```

This is a bounded closure projection, not a proof of Parquet parsing, LLVM
codegen, production-scale cardinalities or performance.

`scope.json` maps Export and Count to `scripts/export_tpch.py`,
`src/aigen_join_bench.c` and `scripts/compare_q16.py`; real-code exactness
is checked by the Q16 comparison receipts.

The model was checked with `tla-ts` 0.0.24 (`tla` CLI, TLC2 rev `tla-ts`);
`tlc-results.txt` records normalized outcomes.

```sh
cd docs/models/q16-distinct
tla -config Q16Distinct.cfg Q16Distinct.tla
tla -config Q16Distinct-pairs.cfg Q16Distinct.tla
tla -config Q16Distinct-badsupplier.cfg Q16Distinct.tla
tla -config Q16Distinct-filter.cfg Q16Distinct.tla
```
