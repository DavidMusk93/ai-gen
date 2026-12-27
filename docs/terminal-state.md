# Fair-duel terminal state and candidate closure

This document records the terminal state of the same-input raw TSV fair duel
and the disposition of every framework candidate rule.

Terminal closure is registry completeness for the current profile suite and
data distribution, not a claim that faster code cannot exist. New data
distributions or profile facts reopen `measure_candidate` with fresh receipts.

## Terminal criteria

| Criterion                                                      | Result                                         |
| -------------------------------------------------------------- | ---------------------------------------------- |
| 44 SF1/SF2 paired receipts exact, eligible, quiet-verified     | met                                            |
| All 22 queries faster than DuckDB                              | met                                            |
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.358936`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 13 closure:

- Range: `0.107601-0.358936` of DuckDB time (2.79x-9.29x faster)
- Worst: `q16 SF1` `0.358936` (was `0.387692`; all `<= 0.50`)
- q16 SF2: `0.334858`; q1 SF1/SF2: `0.189942` / `0.191954`
- q2 SF1/SF2: `0.273915` / `0.210609`; q3: `0.203402` / `0.204291`
- q5 SF1/SF2: `0.225209` / `0.213487`; q6: `0.161466` / `0.158024`
- q7 SF1/SF2: `0.274336` / `0.273747`; q8: `0.197014` / `0.193427`
- q9 SF1/SF2: `0.227914` / `0.230829`; q10: `0.175385` / `0.171418`
- q11 SF1/SF2: `0.291806` / `0.235031`; q13: `0.177796` / `0.169642`
- q17 SF1/SF2: `0.267162` / `0.270105`; q18: `0.159208` / `0.152594`
- q19 SF1/SF2: `0.148323` / `0.141666`; q20: `0.154354` / `0.143891`
- q21 SF1/SF2: `0.244800` / `0.237146`; q22: `0.216425` / `0.182125`
- q14 SF1/SF2: `0.112871` / `0.107601`; q15: `0.111561` / `0.108844`

Wave 13 execution refinements (paired SF2 profile A/B on core 37):

- Raw scan hot state (`mask`, `chunk_start`, `cursor`, `field_start`,
  `total_rows`, `row_offsets`, `tile_rows`, filter callback/context) now
  stays in local registers across the tile and eager open fill loops, syncing
  only at tile yield, EOF and error paths; `raw_store_field` receives `base`
  and `bytes` explicitly instead of reloading table bounds per field. Perf
  annotation showed `reader->mask`/`cursor` reloaded after every inlined
  `void *` column store, forming a store-to-load forwarding chain.
- 1..8 digit integers and 4..8 byte two-fraction decimals align and zero-pad
  one eight-byte word, validate all bytes with one SSE2
  `psubb`/`pminub`/`pcmpeqb` range test and convert with three `pmaddwd`
  stages; DEC2 removes the dot and folds whole+fraction digits into one pass,
  while longer, signed, wide and malformed forms keep the exact SWAR or
  scalar fallbacks. Ten-byte dates validate eight digits with one SWAR check
  and extract year and month/day with paired multiply-add stages, reusing the
  civil-day table and `days_from_civil` for years outside 1900..2100.
- Paired compile totals stay flat `320.0 -> 319.8 ms` (`-0.08%`), and paired
  execution totals drop `10233.2 -> 9335.4 ms` (`-897.9 ms`, `-8.77%`) with
  all 22 queries improving. Scan nodes carry most of the win: q9 scan7
  `585.9 -> 494.3 ms` (`-91.7 ms`), q1 scan0 `611.0 -> 530.5 ms`
  (`-80.4 ms`), q8 scan11 `473.6 -> 397.1 ms` (`-76.5 ms`), q3 scan2
  `432.2 -> 369.1 ms` (`-63.1 ms`), q5 scan10 `403.0 -> 340.6 ms`
  (`-62.4 ms`) and q21 scan3 `398.8 -> 337.8 ms` (`-61.1 ms`); scan nodes
  with old time `>= 20 ms` total `6690.0 -> 5887.1 ms` (`-802.9 ms`,
  `-12.0%`).
- Schema microbench confirmed both mechanisms: all 7 q1 columns
  `613.2 -> 531.1 ms` (`-13.4%`), skip-only delimiter loop
  `234.4 -> 215.3 ms` (`-8.2%`), q8 mixed I32/DEC2 schema
  `461.8 -> 399.8 ms` (`-13.4%`) and q6 four-column schema
  `433.2 -> 377.8 ms` (`-12.8%`).
- Rejected/iterated during Wave 13: high-match host join probe prefetch
  (q7 join8 `-7.6 ms` but q7 join9 `+12.7 ms`, q9 join8 `+11.3 ms`, q21
  join12 `+6.1 ms`, q5 `+9.9 ms`, net negative) and host CNF compound filter
  (q12 filter3 `111 -> 214 ms`, q19 `118 -> 122 ms`, net negative) were
  measured and fully reverted; the accepted lever moved to raw scan parsing
  and loop state.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| --------------------------------- | ---------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe. Wave 10 samples up to 256 probe rows and routes sparse matches (`<=1/3`) to a host hash-probe kernel with width-grouped output copies (`join_host_probe_routed`, 27 nodes / 69,046,747 rows), keeping high-match q7 joins on generated probes.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy. Wave 10 staged/two-pass tile parse regressed q3 `+89 ms`, q9 `+86 ms` and q21 `+54 ms`, keeping the fused tile loop.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. Wave 10 sampled host join probes keep paired compile flat at `330.1 -> 330.7 ms`. Wave 11 host range filters skip generated filter kernels and cut paired compile totals `331.1 -> 320.0 ms`. Wave 12 SSE2 compare filters stay on existing host comparisons and keep compile flat at `319.2 -> 320.2 ms`. Wave 13 raw digit/date parsing and local scan state keep paired compile flat at `320.0 -> 319.8 ms` while cutting SF2 execute totals by `897.9 ms` (`-8.77%`). q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar/range/vector filters      | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing. Wave 11 host range filters (`filter_host_range_routed`, 9 nodes / 62,991,984 rows) add SSE2 mask loops for same-column numeric/date bounds and skip generated filter kernels. Wave 12 host compare SIMD filters (`filter_host_compare_simd_routed`, 8 nodes / 59,742,309 rows) add SSE2 masks for single-leaf int32 comparisons. Wave 13 SSE2 digit conversion, single-pass DEC2, SWAR ten-byte dates and localized tile/open scan state cut scan node time `-12.0%` on the 33 nodes above 20 ms without changing filter routing or policy facts.                                                                                                                                                                                           |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.211).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |

## Verification gates

- Local `make test`, `make test-filc`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `66ac70fca6298d77c883d06086fae5ad0e2c83c70c17925ab936a5b016fc7c63`
  and binary SHA-256
  `b950c267caebec49333a6c60d4672e7bb7b0c4376443fa91264f01246ff347f3`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched candidate rules, 19 matched regimes including
  `filter_host_compare_simd_routed`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
