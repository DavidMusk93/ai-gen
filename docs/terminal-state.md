# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.382339`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 10 closure:

- Range: `0.131068-0.382339` of DuckDB time (2.62x-7.63x faster)
- Worst: `q16 SF1` `0.382339` (was `0.375808`; all `<= 0.50`)
- q16 SF2: `0.361523`; q1 SF1/SF2: `0.212879` / `0.209703`
- q2 SF1/SF2: `0.282628` / `0.234168`; q3: `0.232976` / `0.226480`
- q5 SF1/SF2: `0.258496` / `0.245730`; q6: `0.170814` / `0.167246`
- q7 SF1/SF2: `0.295768` / `0.296266`; q8: `0.229793` / `0.222665`
- q9 SF1/SF2: `0.257502` / `0.258301`; q10: `0.187107` / `0.179105`
- q11 SF1/SF2: `0.322629` / `0.256952`; q13: `0.183471` / `0.172362`
- q17 SF1/SF2: `0.284857` / `0.284793`; q18: `0.175619` / `0.170063`
- q19 SF1/SF2: `0.149464` / `0.144406`; q20: `0.184143` / `0.172698`
- q21 SF1/SF2: `0.274647` / `0.267051`; q22: `0.248263` / `0.221870`
- q14 SF1/SF2: `0.137171` / `0.131068`; q15: `0.141792` / `0.136876`

Wave 10 execution refinements (paired SF2 profile A/B on core 37):

- Sparse-match single fixed-width inner joins sample up to 256 probe rows;
  when matched rows are `<= 1/3` they run a host hash-probe kernel with
  4/8-byte width-grouped output copies, while high-match probes keep
  generated JIT probes. Paired compile totals stay flat
  `330.1 -> 330.7 ms` (`+0.6 ms`), and paired execution totals drop
  `10520.1 -> 10439.7 ms` (`-80.4 ms`, `-0.76%`): q17
  `576.8 -> 552.1 ms` (`-4.28%`), q8 `705.1 -> 682.9 ms`, q9
  `1023.3 -> 1006.1 ms`, q3 `664.4 -> 647.6 ms`, q5
  `646.4 -> 635.2 ms`, q10 `474.9 -> 465.5 ms`, q11
  `65.6 -> 62.4 ms` and q2 `57.6 -> 56.6 ms`; join nodes alone save about
  `108.6 ms`, while scan-layout noise leaves q20 `+10.1 ms`, q1
  `+5.7 ms`, q12 `+5.1 ms` and other queries near 1%. Profile records 27
  host-probe join nodes covering `69,046,747` probe rows across q2/q3/q5/
  q8/q9/q10/q11/q12/q15/q17/q18/q19/q20/q21; single-run profile compile
  totals drop `337.9 -> 329.8 ms` and execute range is `29-1006 ms`.
- Rejected/iterated during Wave 10: staged/two-pass raw tile parse
  regressed q3 `+89 ms`, q9 `+86 ms`, q21 `+54 ms`, q8 `+37 ms`,
  q5 `+42 ms`, q14 `+17 ms` and q15 `+12 ms`; standalone single-key join
  direct hash fallback regressed q17 join5 `104.8 -> 124.4 ms` and q16
  join5 `6.9 -> 17.0 ms`; unsampled host inner probes with per-cell switch
  copies regressed q7 join8/9/10 by `+57/+29/+38 ms` before width-grouped
  copies and matched-fraction sampling kept high-match joins on generated
  probes.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| --------------------------------- | ---------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe. Wave 10 samples up to 256 probe rows and routes sparse matches (`<=1/3`) to a host hash-probe kernel with width-grouped output copies (`join_host_probe_routed`, 27 nodes / 69,046,747 rows), keeping high-match q7 joins on generated probes.                                                                                                                                                                                                                                                                                           |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy. Wave 10 staged/two-pass tile parse regressed q3 `+89 ms`, q9 `+86 ms` and q21 `+54 ms`, keeping the fused tile loop.                                                                                                                                                                                                                                                                                                                                   |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. Wave 10 sampled host join probes keep paired compile flat at `330.1 -> 330.7 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing.                                                                                                                                                                                                                                                                                                                                                     |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.213).                                                                                                                                                                                                                                                               |

## Verification gates

- Local `make test`, `make test-filc`, framework 19 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `31f5cbc86877b302b37f928e02ca695fab86bbc80716e79bc9afb101749cb80d`
  and binary SHA-256
  `b525ceb524986c1be4460c9baa87a788ebb3db84c6084e6de2ac45dcb6756244`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched candidate rules, 17 matched regimes including
  `join_host_probe_routed`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
