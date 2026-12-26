# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.377681`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 8 closure:

- Range: `0.142884-0.377681` of DuckDB time (2.65x-7.00x faster)
- Worst: `q16 SF1` `0.377681` (was `0.376242`; all `<= 0.50`)
- q16 SF2: `0.356887`; q1 SF1/SF2: `0.213415` / `0.214807`
- q2 SF1/SF2: `0.299185` / `0.240050`; q3: `0.238745` / `0.238702`
- q5 SF1/SF2: `0.259728` / `0.248709`; q6: `0.168374` / `0.164950`
- q7 SF1/SF2: `0.297696` / `0.301518`; q8: `0.238289` / `0.231291`
- q9 SF1/SF2: `0.256142` / `0.261583`; q10: `0.193532` / `0.185311`
- q11 SF1/SF2: `0.339640` / `0.269649`; q13: `0.183601` / `0.171083`
- q17 SF1/SF2: `0.297641` / `0.296066`; q18: `0.177232` / `0.172213`
- q19 SF1/SF2: `0.161696` / `0.149968`; q20: `0.181989` / `0.173190`
- q21 SF1/SF2: `0.276508` / `0.269333`; q22: `0.256450` / `0.220116`
- q14 SF1/SF2: `0.148064` / `0.143052`; q15 SF2: `0.142884`

Wave 8 execution refinements (paired SF2 profile A/B on core 37):

- Single numeric-key groups route to typed host kernels for dense-direct,
  sorted and hash modes with column COUNT/SUM/MIN/MAX; specialized selection-
  aware loops cover dense SUM+COUNT/COUNT-only and sorted SUM-only and
  same-column MIN/MAX (with or without COUNT), using local last-key tracking
  and branchless min/max updates. Paired compile totals drop
  `359.2 -> 330.5 ms` (-28.7 ms, -8.0%): q21 `25.47 -> 14.54 ms`, q13
  `12.39 -> 5.73 ms`, q2 `24.17 -> 20.28 ms`, q17
  `15.62 -> 11.96 ms`, q18 `12.57 -> 9.05 ms`. Paired execution totals
  drop `10713.5 -> 10672.9 ms` (-40.7 ms, -0.38%): q21
  `849.0 -> 798.8 ms`, q18 `460.0 -> 457.6 ms`, q17
  `571.9 -> 572.0 ms`, others within about 0.5% layout noise. The SF2
  single-run profile compile totals moved `366.8 -> 339.9 ms`.
- Rejected/iterated during Wave 8: a first generic host single-key loop
  regressed q17 group from `114.7` to `186.9 ms` and q18 from `53.8` to
  `100.0 ms`; dedicated dense/sorted shape loops plus branchless min/max
  brought q18 group to `47.8 ms` and q21 groups from `78.0 + 87.6` to
  `52.6 + 59.7 ms`. This supersedes the Wave 3 decision to keep all single
  numeric-key groups on generated kernels.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| --------------------------------- | ---------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                            |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe.                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts.                                                                                                                                                                                                                                                                                                                                                                                      |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.213).                                                                                                                                                                             |

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `059392cfe673dfd1775d63fdeee0ff5b0b8757ff1d61d2b4e5c62932bc5a5d71`
  and binary SHA-256
  `32739a5fb452b516be763a7efa19c1beaf6f1722b39cf4f01ce8c582692472fe`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched rules, `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.
