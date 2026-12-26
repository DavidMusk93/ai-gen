# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.376159`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 6 closure:

- Range: `0.138594-0.376159` of DuckDB time (2.66x-7.22x faster)
- Worst: `q16 SF1` `0.376159` (was `0.384703`; all `<= 0.50`)
- q16 SF2: `0.371444`; q1 SF1/SF2: `0.209266` / `0.211122`
- q2 SF1/SF2: `0.329298` / `0.262937`; q3: `0.245944` / `0.248051`
- q10 SF1/SF2: `0.197729` / `0.191304`; q11: `0.348733` / `0.304324`
- q17 SF1/SF2: `0.360581` / `0.341642`; q20: `0.185860` / `0.178646`
- q21 SF1/SF2: `0.305786` / `0.315740`; q22: `0.255568` / `0.215740`
- q13 SF1/SF2: `0.215518` / `0.193882`; q19 SF2: `0.154734`

Wave 6 execution refinements (paired SF2 profile A/B on core 37):

- Host project kernels skip generated project functions for column, constant,
  substring and numeric-expression projections. Paired compile medians:
  q1 `11.29 -> 9.18 ms`, q2 `25.48 -> 24.01 ms`, q3 `14.45 -> 11.94 ms`,
  q5 `21.88 -> 20.59 ms`, q8 `28.51 -> 24.29 ms`, q10 `18.17 -> 16.74 ms`,
  q11 `19.02 -> 16.49 ms`, q14 `11.29 -> 10.39 ms`, q17
  `16.80 -> 15.63 ms`, q20 `23.15 -> 19.40 ms`, q21
  `28.35 -> 25.58 ms`, q22 `17.98 -> 16.28 ms`. SF2 profile compile totals
  across all 22 queries dropped `385.4 -> 359.1 ms`; execution stayed neutral
  within paired noise.
- Host single-column string comparison kernels cover equality, inequality,
  prefix and suffix filters and skip generated filter kernels where admitted.
- Rejected after paired measurement: a generic boolean clause interpreter for
  string predicates (q12 filter `+202 ms`, q19 filter `+112 ms`, q16 filter
  `+14 ms`), a same-column range host loop (orders-side fused filters
  regressed 2-4 ms), and a multi-key last-row group cache (q16 group7
  `+1.3 ms` offsetting group8 `-1.5 ms` and q4 group `+1.0 ms`).

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| --------------------------------- | ---------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                               |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe.                                                                                                                                                                                                                                                                                                           |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                                                                                                                                                                                                                                                                                                                                                                                                 |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms, with SF2 compile totals `385.4 -> 359.1 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels.                                                                                                                                                                                                                                                                                                                                                                                   |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                 |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. q1 expression-aggregate string group keeps its generated residual (ratio about 0.209).                                                                                                                                                                                                      |

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `01c80cd74da2cd552be57c8c97c1b21ae9a443bd3437ad11bd86e47186f76c3c`
  and binary SHA-256
  `eace92c3b030decedc9be533ac177d0e63c30ab637f8d8fd38ad3cb38ba729f2`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched rules, `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.
