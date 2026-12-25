# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                                 |
| -------------------------------------------------------------- | ------------------------------------------------------ |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                                    |
| All 22 queries faster than DuckDB                              | met                                                    |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met during Wave 1c; final closure range recorded below |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                              |
| Fil-C, make test, code quality and gate checks                 | pass                                                   |

Final receipts after Wave 2 closure:

- Range: ``0.140391-0.497811` of DuckDB time`
- Worst: `q16 SF1 `0.497811` (at or below 0.50)`
- q19 SF2: ``0.155645` (was 0.164479)`

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                         | Evidence / decision                                                                                                                                                                                                                                     |
| --------------------------------- | ----------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for supported flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits `>=2` predicate columns with `<=50%` sample (q6 regime); single-column date admission regressed q14/q15; string/OR predicates are outside the raw filter shape and stay on typed/JIT paths                                            |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected               | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path                                                                 |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                          | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                        |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                     | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                               |
| `codegen_compile_budget`          | Partially implemented, residual accepted                                            | Wave 1b host-only join kernel skip cut q16 compile 22.9 to about 19.4 ms; remaining compile is per-node filter/group kernels; further cuts would need host kernel rewrite or lazy per-kernel compile                                                    |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel                                            | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4 and no longer qualifies                                                                                                                                           |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; q22 residual rejected                          | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); q22 small filter stays bitwise because branch cost exceeded savings and leaf string-IN short-circuit regressed q12 |
| `group_compact_state_layout`      | Deferred with bounded-risk decision                                                 | Single integer group domain buckets and sorted-group regimes already exist; q16 group is about 11 ms of 70 ms and multi-key string group layout has no measured positive lever yet; retained as future work without blocking terminal state             |

## Verification gates

- Local `make test`, `make test-filc`, framework 15 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner, flow/parquet tool tests.
- `code-lint` 0 findings on changed files; `md-lint`, `check-public-tree.py`,
  `git diff --check`.
- Receipts and profile bound to the final repository digest.
