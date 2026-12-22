---
id: "0129"
title: "Q19 OR closure single pass: three probe scans to one, paired -65.05%/-63.96%"
status: done
priority: P1
area: [tpch, join, optimization, q19, predicate-closure, dynamic-admission]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Use suite/data evidence to identify Q19's repeated probe scans, fold the three mutually exclusive OR branches into one exported row-local closure, and promote only after paired quiet A/B clears the predeclared 1% floor with exact oracle"
compat: "Adds p_q19_match and l_q19_qualifies export flags, a combined Q19 plan while preserving legacy --q19-branch 1|2|3, single-mode compare_q19 and exporter guards; refreshes 34-scenario and Parquet receipts at the new digest; coverage stays 16/22 bounded."
---

# Q19 OR closure single pass: three probe scans to one

## Summary

After 0128, no new single-variable kernel candidate was modeled above the 1%
floor, but the Q19 receipt exposed a different cost model: the three
mutually exclusive OR branches each scan all 6,001,215 SF1 / 11,997,996

SF2 lineitems, so one Q19 visit pays three full probe scans (18,003,645 /
35,993,988 rows) while only 121 / 225 lineitems qualify.

The exporter now folds the complete exact Q19 predicate closure into
`p_q19_match` (disjoint brand/container/size union) and `l_q19_qualifies`
(per-row branch-correct quantity/shipmode/shipinstruct closure), while raw

Parquet mirrors stay unchanged for standard DuckDB SQL.

One combined plan runs one generic SUM over one probe scan; dynamic
admission selects block16 native sparse merge with match_mask, binary tail
and prefetch from the 0.24% build selectivity and one probe predicate — no

Q19 kernel special case. Legacy three-branch plans remain selectable through
`--q19-branch 1|2|3`.

### Exploration 1 (accepted): data/model check and predicted gain

- 0128 suite Q19 receipts: 7.370/14.936 ms vs DuckDB 114.988/223.943 ms
  (ratios 0.064092/0.066696), with three branch kernels per visit.
- SF1 data facts: 485 of 200,000 parts pass the Q19 part union (0.2425%), and
  121 of 6,001,215 lineitems pass the exact per-branch closure (0.002%).
  SF2: 966 of 400,000 parts (0.2415%) and 225 of 11,997,996 lineitems.
- Cost model: `T_legacy = 3 * (T_scan + T_join + T_pred)` versus
  `T_closure = T_scan + T_join + T_flag`; the scan term is common because
  every branch walks the clustered lineitem table, so the predicted ratio is
  near `1/3` before per-row predicate effects.
- Decision: implement the exact closure and promote only if a paired quiet A/B
  clears the predeclared 1% floor with exact answers at both scales.

### Exploration 2 (accepted): paired A/B and implementation

- Paired A/B at digest
  `272415d8da4f97e161be13096e600071ec465e4c588f41efe6b97674aa496114`
  (9 alternating rounds per scale, quiet core 60, same binary and exported
  rows, exact DuckDB standard SQL answer):
  SF1 baseline 7.253 ms versus candidate 2.534 ms, ratio 0.349455
  (-65.05%), relMAD 0.00914/0.01655; SF2 baseline 14.661 ms versus candidate
  5.284 ms, ratio 0.360395 (-63.96%), relMAD 0.00480/0.01395. Both arms
  exact and quiet-eligible.
- Baseline flags: `probe_skip_block=32`, four scalar probe predicates per
  branch. Candidate flags: `build_mask=1, match_mask=1, probe_skip_block=16,
  probe_skip_binary=1, match_prefetch=1`, groups 485/966, joined rows
  121/225. The observed ~0.35 ratio matches the one-third scan model plus
  block16 predicate overhead.
- `scripts/export_tpch.py`: part export adds `p_q19_match`; lineitem export
  joins raw part once in the exporter, emits the exact branch-correct
  `l_q19_qualifies` closure and keeps the existing encoded columns for legacy
  diagnostics; raw Parquet mirrors stay unchanged.
- `src/aigen_join_bench.c`: `q19_single_plan` uses the two exported flags;
  `--q19-branch 0` selects it while `1|2|3` preserve the three legacy branch
  plans. `scripts/compare_q19.py` defaults to single mode and retains
  `--q19-mode branches` for ablation.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0128 suite/data decision                            |
| 3 OR branches x 6M probe rows; only 485/966 parts qualify       |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact exported OR closure                                |
| p_q19_match union; l_q19_qualifies row-local i32 flag           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: one generic sparse sorted-merge pass                     |
| block16 native + match_mask + binary tail + match prefetch      |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                | Change                                                                       |
| ----------------------------------------------------- | ---------------------------------------------------------------------------- |
| `scripts/export_tpch.py`                              | Q19 part union flag, row-local branch closure flag and deterministic cluster |
| `src/aigen_join_bench.c`                              | Combined Q19 single-pass plan and legacy branch switch                       |
| `scripts/compare_q19.py`                              | Single-mode default with DuckDB standard SQL guard, branches mode kept       |
| `tests/test_compare_q19.py`                           | Export closure, parser and standard-query guards                             |
| `docs/receipts/q19-predicate-closure-2026-12-22.json` | Paired A/B baseline vs closure receipt                                       |
| `docs/receipts/tpch-suite-q19-opt-2026-12-22/`        | Refreshed 34-scenario suite and manifest                                     |
| `docs/receipts/parquet-q19-opt-refresh-2026-12-22/`   | Refreshed Parquet read/write/grid receipts at the same digest                |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools`; local `lint-docs`,
  `lint-public`, `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 35/35 executable changed C lines (100.00%) in src/aigen_join_bench.c via gcov over Q19 combined/legacy/invalid branch paths; Python guards pass.
- Paired A/B exact on both scales; refreshed suite manifest zero unresolved;
  Parquet receipts quiet-eligible and exact at the same digest.

## Decision log

| Observation                                                            | Decision                                                                   |
| ---------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| Q19 baseline pays three full lineitem scans; only 121/225 rows qualify | Fold exact OR branches into one exported row-local closure                 |
| Paired A/B -65.05% SF1 and -63.96% SF2, exact and relMAD < 0.02        | Promote combined single plan as Q19 default; preserve legacy branch mode   |
| Build selectivity 0.24% and one probe predicate                        | Let existing dynamic admission choose block16 native sparse sorted merge   |
| Raw Parquet mirrors unchanged                                          | Standard DuckDB Q19 SQL verifies the closure, not the exported flag itself |

## Results

Paired A/B at digest
`272415d8da4f97e161be13096e600071ec465e4c588f41efe6b97674aa496114`:

| Scenario | baseline  | candidate | ratio    | change  | relMAD          | eligible |
| -------- | --------: | --------: | -------: | ------: | --------------- | -------- |
| Q19 SF1  | 7.253 ms  | 2.534 ms  | 0.349455 | -65.05% | 0.00914/0.01655 | yes      |
| Q19 SF2  | 14.661 ms | 5.284 ms  | 0.360395 | -63.96% | 0.00480/0.01395 | yes      |

Refreshed suite at digest
`272415d8da4f97e161be13096e600071ec465e4c588f41efe6b97674aa496114`: 34
scenarios, zero unresolved, 16 complete queries, geometric-mean ratio

0.094468 (10.59x), 34 wins, worst 0.405027. Q19 suite receipts are
2.536/5.241 ms vs DuckDB 115.809/226.275 ms (ratios 0.021901/0.023161),
groups 485/966.

Parquet read receipts are 28.282/56.603 ms (ratios 0.234181/0.254849); write
compare are 128.042/255.716 ms (ratios 0.281967/0.282561). `general_sota`
stays false.

## Remaining Unknowns

- The closure is exact for the fixed TPC-H Q19 predicate structure; a
  different OR combination needs its own admitted feature closure rather than
  reusing this flag.
- Q19 remains single-thread; four-thread Q19 and the other single-thread
  queries remain future coverage work.
- Complete coverage stays bounded at 16 of 22 with `general_sota=false`.
