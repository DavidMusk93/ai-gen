# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.376242`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 7 closure:

- Range: `0.143050-0.376242` of DuckDB time (2.66x-6.99x faster)
- Worst: `q16 SF1` `0.376242` (was `0.376159`; all `<= 0.50`)
- q16 SF2: `0.353568`; q1 SF1/SF2: `0.212519` / `0.212856`
- q2 SF1/SF2: `0.319868` / `0.244517`; q3: `0.238280` / `0.239640`
- q5 SF1/SF2: `0.259650` / `0.251036`; q6: `0.168316` / `0.161426`
- q7 SF1/SF2: `0.296508` / `0.302390`; q8: `0.237954` / `0.232859`
- q9 SF1/SF2: `0.261063` / `0.260347`; q10: `0.191964` / `0.184882`
- q11 SF1/SF2: `0.328217` / `0.268996`; q13: `0.197764` / `0.177241`
- q17 SF1/SF2: `0.299878` / `0.299193`; q18: `0.181163` / `0.172349`
- q19 SF1/SF2: `0.162098` / `0.156988`; q20: `0.181544` / `0.172522`
- q21 SF1/SF2: `0.301227` / `0.290146`; q22: `0.255350` / `0.221534`
- q14 SF1/SF2: `0.148309` / `0.143917`; q15 SF2: `0.143050`

Wave 7 execution refinements (paired SF2 profile A/B on core 37):

- Bounded 8-byte SWAR parsing handles 1..8-digit ASCII integers and
  fixed two-fraction decimals in eager raw tile storage and selected lazy
  decode; out-of-line scalar fallbacks preserve signs, wider values,
  malformed grammar, error text and near-EOF fields. Paired execution medians:
  q8 `883.4 -> 711.6 ms`, q9 `1195.8 -> 1027.7 ms`, q5
  `761.9 -> 651.3 ms`, q17 `661.7 -> 573.9 ms`, q21
  `925.8 -> 850.5 ms`, q7 `972.7 -> 897.7 ms`, q18
  `518.1 -> 462.1 ms`, q3 `692.8 -> 668.6 ms`, q10
  `499.6 -> 481.1 ms`, q20 `426.8 -> 409.5 ms`, q13
  `171.0 -> 155.7 ms`, q6 `380.9 -> 368.5 ms`, q11
  `76.8 -> 66.2 ms`, q2 `62.9 -> 58.6 ms`; paired SF2 execution totals
  drop `11539.0 -> 10737.0 ms` (-802 ms, -7.0%). Compile medians stay
  neutral; date/string/lazy scans without many short numeric fields show
  small mixed layout sensitivity (q1 `821.7 -> 835.3`, q12
  `681.7 -> 693.6`, q14 `313.6 -> 324.1`, q19 `479.0 -> 489.9 ms`).
- Rejected after paired measurement: applying the same SWAR fast paths inside
  `raw_filter_keep` regressed the admitted raw-predicate q6 path by about
  2.7 ms relative to the store/decode scope; that evaluator stays scalar.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| --------------------------------- | ---------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                               |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe.                                                                                                                                                                                                                                                                                                           |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed                                                                                                                                                                                                                                                                                                                                                                                                 |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms, with SF2 compile totals `385.4 -> 359.1 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts.                                                                                                                                                                                                                                         |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                 |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. q1 expression-aggregate string group keeps its generated residual (ratio about 0.209).                                                                                                                                                                                                      |

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `d8a616c51ded6353bc7892868f741ea5f40230baba208b9d1d8f615d750c5586`
  and binary SHA-256
  `ea44db9b190d189665071e9288668bc2958cf02013897cd1391b7e0b33f95d28`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched rules, `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.
