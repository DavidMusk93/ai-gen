# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

Terminal closure is registry completeness for the current profile suite and
data distribution, not a claim that no faster implementation exists. Measured
regimes leave the candidate set; new distributions, new profile facts or new
candidate rules reopen `measure_candidate` and require fresh paired receipts.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.376933`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 11 closure:

- Range: `0.113113-0.376933` of DuckDB time (2.65x-8.84x faster)
- Worst: `q16 SF1` `0.376933` (was `0.382339`; all `<= 0.50`)
- q16 SF2: `0.370589`; q1 SF1/SF2: `0.209886` / `0.212705`
- q2 SF1/SF2: `0.294748` / `0.232875`; q3: `0.231632` / `0.233562`
- q5 SF1/SF2: `0.255359` / `0.242235`; q6: `0.171056` / `0.167057`
- q7 SF1/SF2: `0.277269` / `0.289591`; q8: `0.224774` / `0.218325`
- q9 SF1/SF2: `0.256847` / `0.255161`; q10: `0.183070` / `0.179434`
- q11 SF1/SF2: `0.324990` / `0.256729`; q13: `0.181363` / `0.170632`
- q17 SF1/SF2: `0.288118` / `0.286945`; q18: `0.176366` / `0.169077`
- q19 SF1/SF2: `0.150962` / `0.146046`; q20: `0.167868` / `0.159080`
- q21 SF1/SF2: `0.279411` / `0.271678`; q22: `0.231362` / `0.202097`
- q14 SF1/SF2: `0.123833` / `0.113113`; q15: `0.128355` / `0.123905`

Wave 11 execution refinements (paired SF2 profile A/B on core 37):

- Same-column numeric/date range predicates (top-level AND of a lower and
  upper column-bound comparison) compile to a host range kernel. 32-bit/date
  columns without input selection and with in-range constants use an SSE2
  four-lane compare mask plus `ctz` selection compaction; selected rows and
  wide or out-of-range bounds use scalar int32/int64 loops. Generated filter
  kernels are skipped when a host filter is admitted. Paired compile totals
  drop `331.1 -> 320.0 ms` (`-11.1 ms`, `-3.35%`), and paired execution totals
  drop `10462.8 -> 10343.2 ms` (`-119.6 ms`, `-1.14%`): q20
  `414.9 -> 378.3 ms` (`-8.83%`), q22 `70.4 -> 64.0 ms` (`-9.07%`), q14
  `294.3 -> 268.5 ms` (`-8.79%`), q15 `303.8 -> 277.3 ms` (`-8.73%`), q7
  `905.6 -> 871.7 ms` (`-3.74%`), q8 `685.0 -> 673.8 ms` (`-1.63%`), q5
  `638.2 -> 631.1 ms` (`-1.12%`) and q4 `531.0 -> 527.9 ms` (`-0.59%`);
  q10 stays flat and remaining queries stay within mixed layout noise.
  Profile records 9 host range filter nodes covering `62,991,984` rows
  across q4/q5/q7/q8/q10/q14/q15/q20/q22; single-run profile compile totals
  drop `329.8 -> 320.1 ms` and execute range is `29-1000 ms`.
- Rejected/iterated during Wave 11: a general DNF compound host filter
  prototype with numeric/string AND/OR/NOT leaves and per-row leaf dispatch
  regressed q12 filter3 `111 -> 306 ms`, q19 filter2 `118 -> 218 ms` and q7
  filter11 `31 -> 57 ms`; scalar same-column range loops alone gave only
  mixed small wins before the SSE2 four-lane mask loop. The final mechanism
  admits only same-column numeric/date bound pairs and keeps other compound
  predicates on generated kernels.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| --------------------------------- | ---------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe. Wave 10 samples up to 256 probe rows and routes sparse matches (`<=1/3`) to a host hash-probe kernel with width-grouped output copies (`join_host_probe_routed`, 27 nodes / 69,046,747 rows), keeping high-match q7 joins on generated probes.                                                                                                                                                                                                                                                                                                                                                                                                       |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy. Wave 10 staged/two-pass tile parse regressed q3 `+89 ms`, q9 `+86 ms` and q21 `+54 ms`, keeping the fused tile loop.                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. Wave 10 sampled host join probes keep paired compile flat at `330.1 -> 330.7 ms`. Wave 11 host range filters skip generated filter kernels and cut paired compile totals `331.1 -> 320.0 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar/range filters             | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing. Wave 11 host range filters (`filter_host_range_routed`, 9 nodes / 62,991,984 rows) add SSE2 mask loops for same-column numeric/date bounds and skip generated filter kernels.                                                                                                                                                                                                                                                                                   |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.213).                                                                                                                                                                                                                                                                                                                                                                           |

## Verification gates

- Local `make test`, `make test-filc`, framework 20 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `ed6f626b7511dd7dc70e9715f6e5b279604b0552f54e0f7f3b7e68bff6faba32`
  and binary SHA-256
  `9a693970b25053f4302686cd243640fbf7c582f3a0866c3a23357133f0ffaa89`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched candidate rules, 18 matched regimes including
  `filter_host_range_routed`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
