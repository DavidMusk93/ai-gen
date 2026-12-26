# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.375808`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 9 closure:

- Range: `0.129522-0.375808` of DuckDB time (2.66x-7.72x faster)
- Worst: `q16 SF1` `0.375808` (was `0.377681`; all `<= 0.50`)
- q16 SF2: `0.367592`; q1 SF1/SF2: `0.210538` / `0.212430`
- q2 SF1/SF2: `0.303375` / `0.238373`; q3: `0.237070` / `0.237515`
- q5 SF1/SF2: `0.260990` / `0.249313`; q6: `0.169424` / `0.165523`
- q7 SF1/SF2: `0.294741` / `0.298047`; q8: `0.235424` / `0.229638`
- q9 SF1/SF2: `0.257608` / `0.260594`; q10: `0.190541` / `0.183102`
- q11 SF1/SF2: `0.329811` / `0.268211`; q13: `0.182776` / `0.173277`
- q17 SF1/SF2: `0.298722` / `0.297549`; q18: `0.178003` / `0.170448`
- q19 SF1/SF2: `0.150137` / `0.145257`; q20: `0.180543` / `0.170388`
- q21 SF1/SF2: `0.274648` / `0.268809`; q22: `0.256338` / `0.219624`
- q14 SF1/SF2: `0.135095` / `0.129522`; q15: `0.140131` / `0.135264`

Wave 9 execution refinements (paired SF2 profile A/B on core 37):

- Low-selectivity lazy scans record row start offsets instead of per-row
  slices and decode selected deferred fields from mapped TSV text in one
  multi-column pass; higher-selectivity lazy scans keep the Wave 8 slice
  path. Paired compile totals stay flat `330.1 -> 330.2 ms` (`+0.1 ms`),
  and paired execution totals drop `10672.3 -> 10546.4 ms` (`-125.9 ms`,
  `-1.18%`): q19 `489.1 -> 448.4 ms`, q14 `323.3 -> 291.9 ms`,
  q15 `318.4 -> 301.2 ms`, q12 `689.4 -> 679.0 ms`, q4
  `537.1 -> 528.8 ms`, q10 `482.9 -> 475.8 ms`, q5
  `651.5 -> 645.6 ms` and q20 `409.0 -> 404.3 ms`; remaining queries stay
  within about 1% mixed layout noise. Profile records 14 compact lazy scan
  nodes covering `59,383,312` rows across q2/q4/q8/q9/q10/q12/q14/q15/q16/
  q17/q19/q20/q22; q14/q15/q19 scan parse nodes drop
  `262.9 -> 226.7`, `263.5 -> 233.6` and `345.0 -> 291.5 ms`, with
  single-run profile compile totals `339.9 -> 337.9 ms` and execute range
  `29-1021 ms`.
- Rejected/iterated during Wave 9: an always-compact lazy layout saved
  26-34 ms on scan parse nodes but regressed total execution q7
  `962 -> 1145 ms` (`+183 ms`), q10 `475 -> 543 ms` (`+67 ms`), q20
  `406 -> 476 ms` (`+70 ms`) and q3 `668 -> 763 ms` (`+95 ms`); adding
  single-pass multi-column decode reduced those all-compact regressions
  (`q7 +100`, `q20 +30`, `q3 +66` in the next paired pass) before the
  1/8 adaptive compact threshold and restoring the Wave 8 non-compact
  slice decode loop removed them while keeping q14/q15/q19 wins.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| --------------------------------- | ---------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                            |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe.                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy.                                                                                                                                                                                                                                                                                                                                                                      |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar filters                   | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing.                                                                                                                                                                                                                                                                   |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.213).                                                                                                                                                                             |

## Verification gates

- Local `make test`, `make test-filc`, framework 18 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `b63ecf7c975b5560209c1bdf1b4df6b81833ce0a2d3f4df2bf8c7d4cc4c63918`
  and binary SHA-256
  `6f92f1039c07ad441aded387f02bd7512be45b5d18b4508eab106536bb6e5f52`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched rules, 16 matched regimes including
  `scan_lazy_compact_offsets`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
