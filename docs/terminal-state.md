# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.384703`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 5 closure:

- Range: `0.141232-0.384703` of DuckDB time (2.60x-7.08x faster)
- Worst: `q16 SF1` `0.384703` (was `0.418402`; all `<= 0.50`)
- q16 SF2: `0.373626`; q1 SF1/SF2: `0.213740` / `0.214814`
- q3 SF1/SF2: `0.249704` / `0.250302`; q4: `0.239836` / `0.234689`
- q12 SF1/SF2: `0.187557` / `0.191049`
- q17 SF1/SF2: `0.367274` / `0.347936`; q21: `0.310532` / `0.320069`
- q22 SF1/SF2: `0.263141` / `0.224301`
- q13 SF1/SF2: `0.214277` / `0.200526`; q19 SF2: `0.155540`

Wave 5 execution refinements (paired SF2 profile A/B on core 37):

- Host scalar filter loops: q1 filter1 `29.43 -> 8.33 ms`, q3 filters
  `21.75/47.78 -> 13.90/25.25 ms`, q4 filter3 `74.93 -> 51.16 ms`, q12
  filter2 `38.75 -> 30.40 ms`, q21 filters `76.00/14.37 -> 52.31/9.41 ms`;
  paired totals q1 `863.39 -> 845.25 ms`, q3 `744.21 -> 715.97 ms`, q4
  `575.45 -> 553.27 ms`, q12 `703.19 -> 694.71 ms`, q21
  `1006.39 -> 965.22 ms`. Same-column numeric ranges and general numeric
  conjunctions stayed on generated kernels after paired regressions of about
  3-5 ms on fused filters and 3.2 ms on q6 raw-candidate verification.
- Ranked stable radix top-N: q16 top-N `9.29 -> 2.81 ms` (paired q16 total
  `108.44 -> 100.42 ms`, compile `10.12 -> 8.64 ms`); SF2 profile compile
  totals across all 22 queries dropped `402.3 -> 385.4 ms`.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| --------------------------------- | ---------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                 |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe.                                                                                                                                                                                                                                                                                                                                             |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| `codegen_compile_budget`          | Host join/group/filter skips implemented; lazy residual bounded                    | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters for single-column numeric compares and LIKE plus ranked top-N cut q16 compile to 8.68 ms, q1 to 11.18 ms, q3 to 14.49 ms, q4 to 10.74 ms, q9 to 21.43 ms, q12 to 13.77 ms, q13 to 12.49 ms, q18 to 12.60 ms, q21 to 28.40 ms and q22 to 18.11 ms. q16 compile share stays below 0.10, leaving matched compile hypotheses on q2/q11/q22; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5 host scalar filter routing covers admitted single-column numeric compares and LIKE filters without generated `rel_filter_*` kernels.                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE filters evaluated on host rows           | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5 host LIKE filter path skips generated LIKE kernels for q9/q13/q16 and keeps exact negated LIKE semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                         |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. q1 expression-aggregate string group keeps its generated residual (ratio about 0.214).                                                                                                                                                                                                                                        |

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `0face8bbd3096365f1681f19100fe426381f4758bddb440d95da62de0fc5eca5`
  and binary SHA-256
  `04aa1e58566a2cbab0fcf81801980ff6e9c40c5c47a9bd444cd72c7e5bba38bb`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched rules, `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.
