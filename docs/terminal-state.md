# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.434145`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 3 closure:

- Range: `0.140370-0.434145` of DuckDB time
- Worst: `q16 SF1` `0.434145` (was `0.497811`; all `<= 0.50`)
- q16 SF2: `0.413597`; q17 SF1/SF2: `0.369871` / `0.345591`
- q19 SF2: `0.156466` (was `0.155645`)

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                         | Evidence / decision                                                                                                                                                                                                                                                                                                                         |
| --------------------------------- | ----------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for supported flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits `>=2` predicate columns with `<=50%` sample (q6 regime); single-column date admission regressed q14/q15; string/OR predicates are outside the raw filter shape and stay on typed/JIT paths                                                                                                                                |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected               | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path                                                                                                                                                     |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                          | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                                                                                                            |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                     | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                   |
| `codegen_compile_budget`          | Host join/group skips implemented; lazy residual bounded                            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; remaining filter/expression-group JIT stays bounded with no positive lazy-compile receipt                                                                                                               |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel                                            | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4 and no longer qualifies                                                                                                                                                                                                                               |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; q22 residual rejected                          | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); q22 small filter stays bitwise because branch cost exceeded savings and leaf string-IN short-circuit regressed q12                                                                                     |
| `group_compact_state_layout`      | Dense direct and host group kernels implemented; q1 residual bounded                | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; host column-key group regime `group_host_kernel_routed` skips generated group functions for q16/q4/q22; q1 expression-aggregate string group stays generated with bounded residual (ratio about 0.217140) |

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner, flow/parquet tool tests.
- `code-lint` 0 findings on changed files; `md-lint`, `check-public-tree.py`,
  `git diff --check`.
- Receipts and profile bound to the final repository digest.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.
