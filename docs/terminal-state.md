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
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.387692`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 12 closure:

- Range: `0.117987-0.387692` of DuckDB time (2.58x-8.48x faster)
- Worst: `q16 SF1` `0.387692` (was `0.376933`; all `<= 0.50`)
- q16 SF2: `0.365380`; q1 SF1/SF2: `0.208525` / `0.210946`
- q2 SF1/SF2: `0.289113` / `0.236320`; q3: `0.229841` / `0.227252`
- q5 SF1/SF2: `0.252216` / `0.241373`; q6: `0.168708` / `0.165937`
- q7 SF1/SF2: `0.286314` / `0.287938`; q8: `0.226399` / `0.220299`
- q9 SF1/SF2: `0.255198` / `0.257629`; q10: `0.185227` / `0.178583`
- q11 SF1/SF2: `0.324643` / `0.259254`; q13: `0.182922` / `0.174653`
- q17 SF1/SF2: `0.289519` / `0.289360`; q18: `0.175098` / `0.169612`
- q19 SF1/SF2: `0.149634` / `0.144595`; q20: `0.168703` / `0.158673`
- q21 SF1/SF2: `0.268634` / `0.258906`; q22: `0.227616` / `0.201425`
- q14 SF1/SF2: `0.118020` / `0.117987`; q15: `0.127384` / `0.122498`

Wave 12 execution refinements (paired SF2 profile A/B on core 37):

- Single-leaf int32 numeric/date comparisons (column-constant in int32 or
  int32 column-column, no input selection) run an SSE2 four-lane compare mask
  loop for EQ/NE/LT/LE/GT/GE and compact set lanes with `__builtin_ctz`; a
  full `0x0F` mask emits four row indices directly, while 64-bit/mixed
  columns, selections and out-of-int32 constants keep scalar int32/int64
  loops. `aigen_rel_host_filter_vector_compare` records the admitted shape;
  generated filter kernels stay skipped for host comparisons. Paired compile
  totals stay flat `319.2 -> 320.2 ms` (`+0.31%`), and paired execution totals
  drop `10359.8 -> 10243.8 ms` (`-116.1 ms`, `-1.12%`): q4
  `531.3 -> 500.3 ms` (`-5.82%`), q21 `795.0 -> 771.3 ms` (`-2.98%`), q12
  `682.1 -> 671.5 ms` (`-1.55%`) and q3 `648.8 -> 646.6 ms` (`-0.34%`);
  filter nodes drop q4 filter3 `50.01 -> 27.60 ms`, q21 filter7
  `50.09 -> 28.26 ms`, q12 filter2 `27.60 -> 20.55 ms`, q3 filter4
  `13.91 -> 6.73 ms` and q21 filter9 `9.71 -> 6.34 ms`. Profile records 8
  host compare SIMD nodes covering `59,742,309` input rows across
  q1/q3/q4/q12/q21; single-run profile compile totals are
  `320.1 -> 319.8 ms` and execute range is `29-1007 ms`.
- Rejected/iterated during Wave 12: the first SSE2 compare prototype without
  a dense-mask fast path regressed all-pass q1 filter1 `5.66 -> 11.82 ms`
  because `ctz` emitted every row individually; the full-mask direct-store
  path returned q1 filter1 to its scalar baseline while keeping selective
  wins. Mixed int32/int64 column comparisons remain on the scalar path; the
  general DNF string compound host filter prototype from Wave 11 stays
  rejected.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| --------------------------------- | ---------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe. Wave 10 samples up to 256 probe rows and routes sparse matches (`<=1/3`) to a host hash-probe kernel with width-grouped output copies (`join_host_probe_routed`, 27 nodes / 69,046,747 rows), keeping high-match q7 joins on generated probes.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy. Wave 10 staged/two-pass tile parse regressed q3 `+89 ms`, q9 `+86 ms` and q21 `+54 ms`, keeping the fused tile loop.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. Wave 10 sampled host join probes keep paired compile flat at `330.1 -> 330.7 ms`. Wave 11 host range filters skip generated filter kernels and cut paired compile totals `331.1 -> 320.0 ms`. Wave 12 SSE2 compare filters stay on existing host comparisons and keep compile flat at `319.2 -> 320.2 ms`. q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar/range/vector filters      | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing. Wave 11 host range filters (`filter_host_range_routed`, 9 nodes / 62,991,984 rows) add SSE2 mask loops for same-column numeric/date bounds and skip generated filter kernels. Wave 12 host compare SIMD filters (`filter_host_compare_simd_routed`, 8 nodes / 59,742,309 rows) add SSE2 masks for single-leaf int32 comparisons.                                                                                                                                                                                                                                             |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.211).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |

## Verification gates

- Local `make test`, `make test-filc`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `ac078ee2a494af1e17d26a5737c28dab677d7d79ffab98d6344c3c2c15d54384`
  and binary SHA-256
  `9ebe4d877d9bcaf500c20fc2dd56c8a0f97baff4478ddce23ce1edf7ad0bc837`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched candidate rules, 19 matched regimes including
  `filter_host_compare_simd_routed`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
