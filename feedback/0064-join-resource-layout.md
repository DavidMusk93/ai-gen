---
id: "0064"
title: "Q3 join resource layout: compact sums and 32-bit counts from admitted bounds"
status: done
priority: P0
area: [join, layout, measurement, orchestration]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Reduce join table stride and count/clear bytes for the single-thread complex Q3 scenario without changing kernel semantics"
compat: "Kernel ABI and exactness are unchanged; legacy layout remains selectable through AIGEN_JOIN_LEGACY_LAYOUT and grid ablations keep every rejected candidate."
---

# Q3 join resource layout

## Summary

The Q3 single-thread suite baseline was still using the legacy join layout:
four aggregate slots even though Q3 has two aggregates, 64-bit counts even
when the probe fits 32 bits, and full table clears around timed

rounds. The join grid now includes three single-thread resource candidates
on top of the existing baseline: `baseline_compact_sums`,
`baseline_compact_c32`, and `baseline_compact_c32_fused`.

Paired 21-round grid results on the physical host (capacity 1,048,576 at SF1
and 4,194,304 at SF2, predeclared 1% margin):

| Scale | baseline ms | compact_sums ms | compact_c32 ms | compact_c32_fused ms | Decision             |
| ----- | ----------: | --------------: | -------------: | -------------------: | -------------------- |
| SF1   | 73.460      | 72.085          | 71.515         | 72.660               | compact_c32 carried  |
| SF2   | 108.847     | 103.823         | 101.632        | 104.407              | compact_c32 resolved |

`auto_plan.py` carries `baseline_compact_c32` at both scales. SF2 resolves
it against `compact_sums` by 2.15%.

SF1's incremental lead over `compact_sums` was 0.8% and a dedicated rerun
measured 0.49%, so that incremental comparison remains unresolved at the 1%
floor; both scales still show compact layout well ahead of legacy

baseline (SF1 -2.65%, SF2 -6.63%). Fused clear is rejected for this
single-thread shape: it is slower than compact_c32 at both scales.

The promoted dynamic policy derives layout from admitted plan/data bounds:
`compact_sums` uses the plan's aggregate count (2 here) as the stride, and
`compact_counts` is enabled only when `probe.rows <= UINT32_MAX`;

otherwise the 64-bit count layout is retained. `AIGEN_JOIN_LEGACY_LAYOUT=1`
keeps the legacy layout measurable.

A fresh suite rerun with the promoted layout changes Q3 absolute time from
74.952 ms to 72.840 ms at SF1 and from 108.825 ms to 102.504 ms at SF2; Q3
SF2 stays faster than DuckDB (ratio 0.656444) while Q3 SF1 remains

slightly slower (ratio 1.024987) because DuckDB also varied faster.

## Architecture / Flow

```text
graph: flat
[admitted plan: aggregate_count] + [probe.rows <= UINT32_MAX]
                                  |
           [compact_sums stride = aggregate_count]
           [compact_counts = 32-bit when bound admits]
                                  |
             [join kernel table write / probe / reduce]
                                  |
       [paired grid: baseline vs compact_sums vs compact_c32 vs fused]
                                  |
       [auto_plan: carry compact_c32; retain fused rejection & SF1 tie]
```

The kernel codegen and validation already supported compact sums/counts;
this iteration connects them to the single-thread benchmark and promotes the
bounds-derived policy.

`aigen_join_bench` allocates only the selected count array and copies only
`aggregate_count` sums when building the exactness and top-10 views.

`compare_q3.py` records `compact_sums`, `compact_counts` and `layout_policy`
in the engine configuration, so the suite receipt proves which layout ran.

## Code targets

| Target                                         | Change                                                                                          |
| ---------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| `src/aigen_join_grid.c`                        | Add three single-thread compact/fused candidates to the paired grid                             |
| `src/aigen_join_bench.c`                       | Dynamic compact sums/counts default, selected count allocation, compact stride exactness copies |
| `scripts/compare_q3.py`                        | Record compact layout flags and dynamic layout policy in the engine configuration               |
| `docs/receipts/join-resource-2026-12-18/`      | Grid and auto-plan receipts for SF1/SF2 and the incremental follow-up                           |
| `docs/receipts/tpch-suite-compact-2026-12-18/` | Refreshed six-scenario suite receipts and manifest                                              |

## Verification gates

The grid reports all four candidates exact and eligible with zero mismatched
groups; SF1/SF2 grid receipts and plans are archived, including the rejected
fused arm and the unresolved SF1 incremental comparison.

The bench preserves exact top-10 answers (`answer_checked_against_duckdb:
true`) and exact group digests after promoting the layout.

`make test-lane`, `make test-suite-tools`, `make test-flow-tools`,
`make check-policy`, `make verify`, `make test`, `make test-filc`,
`make test-asan`, `make release-flow`, md-lint, code-lint and

`scripts/check-public-tree.py` are required before commit. Existing join
formal models cover the compact count admission and phase contracts; the
kernel itself is unchanged.

## Decision log

| Observation                                                    | Decision                                                                                   |
| -------------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| Legacy single-thread baseline used stride 4 for 2 aggregates   | Promote stride = aggregate_count from admitted plan shape                                  |
| Probe rows 6M/12M fit UINT32_MAX and 64-bit counts waste bytes | Enable compact_counts only under the existing admission bound; keep legacy fallback        |
| compact_c32 beats baseline at both scales                      | Carry compact_c32; keep compact_sums and fused candidates in the grid for future ablations |
| Fused clear slower than compact_c32 on single-thread Q3        | Reject fused for this shape; retain its grid candidate and numbers                         |
| SF1 incremental c32 vs compact_sums lead <1% at both runs      | Record unresolved at 1% floor; do not claim a resolved incremental win at SF1              |
| Q3 SF1 still loses to DuckDB after layout change               | Keep bounded-suite verdict and pursue probe/build improvements next                        |
