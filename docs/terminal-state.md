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
| Worst receipt ratio `<= 0.50` (at least 2x faster than DuckDB) | met (worst q16 SF1 `0.369668`)                 |
| Same-input protocol, single quiet core, raw TSV, fair receipts | unchanged                                      |
| Framework candidate registry terminal with no open rules       | met (`closure.terminal=true`, `open_rules=[]`) |
| Fil-C, make test, code quality and gate checks                 | pass                                           |

Final receipts after Wave 21 closure:

- Range: `0.095598-0.369668` of DuckDB time (2.71x-10.46x faster)
- Worst: `q16 SF1` `0.369668` (was `0.364837`; all `<= 0.50`)
- q16 SF2: `0.346324`; q1 SF1/SF2: `0.158475` / `0.157974`
- q2 SF1/SF2: `0.253827` / `0.197872`; q3: `0.172408` / `0.172386`
- q4 SF1/SF2: `0.162799` / `0.164713`; q5: `0.197302` / `0.191371`
- q6 SF1/SF2: `0.159047` / `0.154588`; q7: `0.228680` / `0.236412`
- q8 SF1/SF2: `0.158916` / `0.155048`; q9: `0.197845` / `0.200596`
- q10 SF1/SF2: `0.147957` / `0.143717`; q11: `0.253784` / `0.195939`
- q12 SF1/SF2: `0.143122` / `0.143990`; q13: `0.169209` / `0.157962`
- q14 SF1/SF2: `0.105995` / `0.095598`; q15: `0.105057` / `0.100681`
- q17 SF1/SF2: `0.189161` / `0.187174`; q18: `0.145681` / `0.139772`
- q19 SF1/SF2: `0.119378` / `0.112798`; q20: `0.136871` / `0.128506`
- q21 SF1/SF2: `0.218422` / `0.213082`; q22: `0.210735` / `0.171576`
Wave 21 vectorized host conjunctions and narrower string filters (paired SF2 profile A/B on core 37):

- Host conjunction filters pre-resolve column pointers, broadcast constants and
  compare codes outside the row loop and process eight rows per iteration with
  two SSE2 masks. Generated string equality for literals shorter than eight
  bytes uses one masked 64-bit load, and ORs of same-column EQ literals share
  one word load with length-masked compares over padded raw mappings.
  q12 node 3 `62.4 -> 54.4 ms` (`-12.8%`); q19 node 2 `49.5 -> 41.4 ms` (`-16.4%`);
  q7 node 11 `14.8 -> 13.1 ms` (`-11.7%`).
- Paired compile totals drop to `321.2 -> 318.4 ms`
  (`-0.85%`), while paired execution totals change
  `7992.5 -> 7974.7 ms` (`-17.8 ms`,
  `-0.22%`): q12 execute `521.7 -> 512.2 ms` (`-1.83%`); q19 execute `356.7 -> 347.2 ms` (`-2.67%`);
  q7 execute `707.9 -> 710.9 ms` (`+0.43%`).
- Profile totals: scan `5716.0 -> 5690.3 ms`,
  join `1147.4 -> 1152.5 ms`, filter
  `383.5 -> 355.8 ms`, group
  `500.0 -> 508.1 ms`.
- Rejected/iterated during Wave 21: flat host group expressions regressed q1
  group (`+342 ms`); DEC2/date value memoization regressed q1 (`+28%`);
  date table/scalar variants, packed field dispatch (`+6%`), delimiter loop
  unrolling (`+2%`), mixed branchless sorted groups, join-probe prefetch,
  mixed join filter compaction, wider 48 MB direct join domains and 4096-row
  tiles were neutral to slower. All were measured and not kept.

Wave 20 branchless string filters, padded raw mappings and cached expressions (paired SF2 profile A/B on core 37):

- Raw mappings reserve one readable zero tail page so generated constant string
  equality compares up to 64 literal bytes unconditionally and masks the result
  with the length predicate; longer literals keep the branch path. Codegen
  caches same-block expressions and compiles top-level string AND predicates
  branchlessly; host four-byte conjunction literals compare a precomputed word;
  LIKE and generated selection loops compact without per-row branches.
  q19 node 2 `108.6 -> 49.5 ms` (`-54.4%`); q7 node 11 `32.0 -> 15.0 ms` (`-53.1%`);
  q1 node 2 `180.0 -> 176.1 ms` (`-2.2%`); q12 node 3 `63.2 -> 62.6 ms` (`-1.0%`).
- Paired compile totals drop to `328.6 -> 320.9 ms`
  (`-2.36%`), while paired execution totals drop
  `8069.2 -> 7983.9 ms` (`-85.2 ms`,
  `-1.06%`): q19 execute `416.1 -> 356.0 ms` (`-14.45%`); q7 execute `726.2 -> 711.4 ms` (`-2.03%`);
  q1 execute `609.7 -> 607.1 ms` (`-0.42%`); q12 execute `520.7 -> 520.9 ms` (`+0.03%`).
- Profile totals: scan `5760.7 -> 5716.0 ms`,
  join `1157.6 -> 1147.4 ms`, filter
  `462.8 -> 383.5 ms`, group
  `511.3 -> 500.0 ms`.
- Rejected/iterated during Wave 20: wider 16M direct join domains allocated
  about 48 MB arrays for roughly 10 ms of gain; filtered join-probe prefetch
  regressed q8/q9/q17; MAP_POPULATE regressed q12 (`+30 ms`); pure host string
  conjunctions regressed q19 (`+35 ms`); scalar date parsing regressed q1
  (`+35 ms`); raw field-table localization, scalar SWAR digits, switch dispatch,
  extra unroll/packed slices and LLVM O1 were neutral to slower. All were
  measured and not kept.

Wave 19 branchless host filter compaction (paired SF2 profile A/B on core 37):

- Host string equality/prefix/suffix, scalar compare and scalar range filters
  write the candidate row at the current output slot and advance only on a
  match; single-byte string equality compares one byte directly. Host SSE2
  int32 compare/range loops replace the `movemask`/`ctz` loop with four
  branchless lane stores per vector. q10 node 5 `57.4 -> 15.2 ms` (`-73.6%`);
  q21 node 6 `32.1 -> 13.7 ms` (`-57.3%`); q21 node 7 `26.8 -> 6.7 ms` (`-75.1%`);
  q3 node 6 `27.4 -> 6.4 ms` (`-76.7%`); q4 node 3 `26.9 -> 6.6 ms` (`-75.6%`);
  q7 node 6 `24.3 -> 7.3 ms` (`-70.2%`); q20 node 10 `16.7 -> 6.9 ms` (`-58.8%`);
  q12 node 2 `19.2 -> 14.3 ms` (`-25.5%`).
- Paired compile totals stay near flat at `329.9 -> 330.4 ms`
  (`+0.15%`), while paired execution totals drop
  `8254.8 -> 8077.5 ms` (`-177.3 ms`,
  `-2.15%`): q3 execute `509.4 -> 480.9 ms` (`-5.60%`); q4 execute `397.1 -> 377.4 ms` (`-4.97%`);
  q10 execute `414.6 -> 371.3 ms` (`-10.43%`); q20 execute `311.0 -> 300.8 ms` (`-3.27%`); q21 execute `675.1 -> 631.6 ms` (`-6.44%`).
- Profile totals: scan `5776.1 -> 5760.7 ms`,
  join `1177.0 -> 1157.6 ms`, filter
  `634.7 -> 462.8 ms`, group
  `514.9 -> 511.3 ms`.
- Rejected/iterated during Wave 19: dense/high-match host join probes
  regressed q7 (`+130 ms`) and q9 (`+26 ms`); raw string/right-column
  pushdown regressed q12 (`+76 ms`) and slowed q6 (`+31 ms`); localized raw
  field tables regressed q1 all-column (`+4%`); scalar SWAR digits regressed
  q1 DEC2 (`+8%`); generic host group expressions regressed q1 group
  (`+605 ms`); extra raw unroll-all and packed slice stores were neutral to
  slower. All were measured and not kept.

Wave 18 hot raw loops and sparse semi/anti host probes (paired SF2 profile A/B on core 37):

- Non-filtered raw tile parsing runs with a GCC `O3` unroll attribute and
  128-byte entry alignment; filtered scanning and deferred decode keep their
  faster default `O2` schedule, and Clang/Fil-C use the portable fallback.
  q1 node 0 `435.1 -> 422.2 ms` (`-3.0%`); q3 node 2 `325.8 -> 318.7 ms` (`-2.2%`);
  q9 node 7 `441.6 -> 429.0 ms` (`-2.9%`); q10 node 2 `204.3 -> 191.2 ms` (`-6.4%`);
  q20 node 4 `224.7 -> 211.0 ms` (`-6.1%`).
- Host join probe compilation accepts SEMI and ANTI with left-only copies, and
  swapped streaming semi/anti probes run a host C kernel that marks build
  match flags through the sparse 64-bit word bitmap filter; the profile reports
  `join_host_probe` on the swap path and the swapped semi/anti fixture asserts
  it: q4 node 4 `57.6 -> 39.6 ms` (`-31.2%`); q4 execute `419.7 -> 393.6 ms` (`-6.22%`).
- Paired compile totals stay near flat at `328.2 -> 329.0 ms`
  (`+0.25%`), while paired execution totals drop
  `8401.8 -> 8239.3 ms` (`-162.6 ms`,
  `-1.94%`). Profile totals: scan `5931.3 -> 5776.1 ms`,
  join `1182.3 -> 1177.0 ms`, filter
  `643.0 -> 634.7 ms`, group
  `507.4 -> 514.9 ms`.
- Rejected/iterated during Wave 18: a two-phase raw ends-buffer parser
  regressed q1 all-column (`+17%`) with lower IPC, a slice-scan column-decode
  parser regressed q1 (`+17%`), DEC2 (`+13%`) and q6 (`+21%`), O3 unroll on
  the filtered raw path regressed q6 (`+5-8 ms`), and unrolling deferred
  decode helpers regressed q6 (`+4 ms`). All were measured and not kept.

## Candidate closure matrix

| Candidate rule                    | Disposition                                                                        | Evidence / decision                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| --------------------------------- | ---------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `scan_raw_predicate_pushdown`     | Implemented for eligible flat numeric/date conjunctions; remaining shapes rejected | Raw filter admits eligible `>=2` predicate columns with `<=50%` sample (q6 regime). Profile records `raw_eligible`/`raw_columns`: 14 raw-eligible scan nodes, 13 single-column rejected shapes and 1 admitted multi-column node; 15 string/OR predicates report `raw_eligible=0`. The rule is gated on `raw_eligible_multi_column_nodes > 0`, removing all 16 previous false candidate hypotheses.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `small_build_domain_probe`        | Build-dominant dense domains implemented; probe-heavy direct rejected              | Wave 1 dense direct join regime `join_dense_domain_probed`; probe-heavy host copy regressed q7 join9/join10, so policy requires `probe_rows <= build_rows`; probe-heavy keeps hash path. Wave 4 host join builds skip the generated build kernel for single fixed-width column keys while keeping the generated probe. Wave 10 samples up to 256 probe rows and routes sparse matches (`<=1/3`) to a host hash-probe kernel with width-grouped output copies (`join_host_probe_routed`, 27 nodes / 69,046,747 rows), keeping high-match q7 joins on generated probes. Wave 16 uses 2x buckets only when `probe_rows > 2 * build_rows` and 1.25x otherwise: q7 node 8 `167.5 -> 157.9 ms` (`-5.7%`) while sparse probe-heavy q8/q9/q17 keep 2x. Wave 17 adds a compact 64-bit word bitmap prefilter gated to host-probe-capable inner joins with at least 128 build rows, at least 262144 probe rows and build rows at most one eighth of probe rows: q17 node 5 `86.1 -> 32.7 ms` (`-62.1%`), q8 node 12 `84.3 -> 37.5 ms` (`-55.5%`) and q9 node 8 `111.5 -> 77.5 ms` (`-30.5%`). Wave 18 extends filtered host probes to SEMI and ANTI joins including swapped streaming probes: q4 node 4 `57.6 -> 39.6 ms` (`-31.2%`) and q4 execute `419.7 -> 393.6 ms` (`-6.22%`).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| `scan_tiled_operator_fusion`      | Declined for remaining single-pass queries                                         | Dominant scans already have fused filter/raw pushdown/lazy payload or host string kernels; introducing tile chains for one-pass shapes adds state without reuse, and earlier raw admission on single-column predicates regressed. Wave 9 adaptive compact lazy offsets (`scan_lazy_compact_offsets`) removes slice stores for low-selectivity lazy scans while higher-selectivity scans keep slice lazy. Wave 10 staged/two-pass tile parse regressed q3 `+89 ms`, q9 `+86 ms` and q21 `+54 ms`, keeping the fused tile loop.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `scan_multi_consumer_fusion`      | Declined under current protocol                                                    | Existing fan-out covers multi-branch scans (`scan_fanout_fused`); remaining multi-consumer cases are independent operator chains where sharing parse needs restructuring with no paired positive evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `codegen_compile_budget`          | Host join/group/filter/project skips implemented; lazy residual bounded            | Wave 1b host-only join skip cut q16 compile 22.9 to 19.4 ms; Wave 3 host column-key group kernels cut q16 compile 19.4 to 11.59 ms; Wave 4 typed inline host group kernels and normal-side host join builds cut q16 compile to 10.14 ms; Wave 5 host scalar filters and ranked top-N cut q16 compile to 8.68 ms; Wave 6 host project kernels and single-column string filters cut q2 to 23.88 ms, q8 to 24.28 ms, q11 to 16.43 ms, q20 to 19.43 ms, q21 to 25.83 ms and q22 to 16.16 ms; Wave 8 single numeric-key host group kernels cut q21 to 14.54 ms, q13 to 5.73 ms, q2 to 20.28 ms, q17 to 11.96 ms and q18 to 9.05 ms, with paired SF2 compile totals `359.2 -> 330.5 ms`. Wave 10 sampled host join probes keep paired compile flat at `330.1 -> 330.7 ms`. Wave 11 host range filters skip generated filter kernels and cut paired compile totals `331.1 -> 320.0 ms`. Wave 12 SSE2 compare filters stay on existing host comparisons and keep compile flat at `319.2 -> 320.2 ms`. Wave 13 raw digit/date parsing and local scan state cut SF2 execute totals by `897.9 ms` (`-8.77%`). Wave 14 DEC2 mask tables, compact field types and SSE2 date extraction keep paired compile flat at `319.2 -> 319.5 ms` while cutting SF2 execute totals by `429.8 ms` (`-4.60%`). Wave 15 `function(mem2reg)` promotes generated kernel loop allocas to SSA at `320.1 -> 327.8 ms` paired compile (`+2.41%`) while cutting SF2 execute totals by `262.9 ms` (`-2.95%`). q16 compile share stays below 0.10; lazy compilation still has no positive paired receipt. Wave 16 gates one-byte string inline to `group_count <= 2` and moves q12 filter3 to the host conjunction compiler: paired compile `326.7 -> 328.5 ms` (`+0.57%`) and execute `8625.6 -> 8529.1 ms` (`-1.12%`). Wave 17 keeps paired compile `330.0 -> 330.4 ms` (`+0.12%`) and cuts execute `8582.5 -> 8435.9 ms` (`-1.71%`). Wave 18 keeps paired compile `328.2 -> 329.0 ms` (`+0.25%`) and cuts execute `8401.8 -> 8239.3 ms` (`-1.94%`). Wave 19 keeps paired compile `329.9 -> 330.4 ms` (`+0.15%`) and cuts execute `8254.8 -> 8077.5 ms` (`-2.15%`). Wave 20 keeps paired compile `328.6 -> 320.9 ms` (`-2.36%`) and cuts execute `8069.2 -> 7983.9 ms` (`-1.06%`). Wave 21 keeps paired compile `321.2 -> 318.4 ms` (`-0.85%`) and cuts execute `7992.5 -> 7974.7 ms` (`-0.22%`).                   |
| `source_tiled_scan_filter_fusion` | Closed by recognizing host string kernel and host scalar/range/vector filters      | Rule excludes queries with `string_kernel_rows > 0`; q13 uses host LIKE kernel mode 4. Wave 5/6 host scalar filter routing covers admitted single-column numeric/string comparisons and LIKE filters without generated `rel_filter_*` kernels. Wave 7 bounded SWAR short-digit scan/decode accelerates raw tile parsing and lazy decode without changing filter routing or policy facts. Wave 9 compact lazy offsets further reduce low-selectivity lazy scan payload cost without changing filter routing. Wave 11 host range filters (`filter_host_range_routed`, 9 nodes / 62,991,984 rows) add SSE2 mask loops for same-column numeric/date bounds and skip generated filter kernels. Wave 12 host compare SIMD filters (`filter_host_compare_simd_routed`, 8 nodes / 59,742,309 rows) add SSE2 masks for single-leaf int32 comparisons. Wave 13 SSE2 digit conversion, single-pass DEC2, SWAR ten-byte dates and localized tile/open scan state cut scan node time `-12.0%` on the 33 nodes above 20 ms. Wave 14 DEC2 mask tables, compact skip-sentinel field types and SSE2 date extraction cut the same scan population by `-6.1%`. Wave 15 ordered field dispatch, one `safe_end` pointer and the 4..8 byte DEC2 fast range cut the same scan population by `-2.4%`, without changing filter routing or policy facts.                                                                                                                                 Wave 16 host filter conjunctions add numeric+string AND leaves under the same `filter_host_compare_simd` regime (q12 node 3 `94.7 -> 64.8 ms` (`-31.5%`)). Wave 19 replaces per-row and per-lane selection branches in host string, compare and range filters with branchless slot-store compaction (q10 node 5 `57.4 -> 15.2 ms` (`-73.6%`); q3 node 6 `27.4 -> 6.4 ms` (`-76.7%`); q21 node 7 `26.8 -> 6.7 ms` (`-75.1%`)). Wave 20 pads raw mappings for branchless literal string equality and caches same-block expressions (q19 node 2 `108.6 -> 49.5 ms` (`-54.4%`); q7 node 11 `32.0 -> 15.0 ms` (`-53.1%`); q1 node 2 `180.0 -> 176.1 ms` (`-2.2%`)). Wave 21 pre-resolves host conjunction leaves over eight rows and uses one masked 64-bit load for short string literals (q12 node 3 `62.4 -> 54.4 ms` (`-12.8%`); q19 node 2 `49.5 -> 41.4 ms` (`-16.4%`); q7 node 11 `14.8 -> 13.1 ms` (`-11.7%`)). |
| `filter_string_like_kernel`       | q19 closed by short-circuit routing; LIKE and scalar filters evaluated on host     | Wave 2 cost-gated string-object short-circuit regime `filter_string_short_circuit_routed` (q19 filter 141.4 to 116.7 ms in profile); Wave 5/6 host LIKE and single-column string comparison kernels skip generated filter kernels and keep exact semantics. q22 small filter stays bitwise because branch cost exceeded savings.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `group_compact_state_layout`      | Dense direct and typed host group kernels implemented; q1 residual bounded         | Wave 3 dense key-domain slots regime `group_dense_domain_routed` cut q13 group 33.8 to 21.45 ms and q17 group 158.1 to 115.03 ms; Wave 4 typed inline host group kernels cut q16 host groups 17.24+12.99 to 16.11+11.33 ms (paired A/B 17.24->16.42 and 12.99->11.50), q4 host group 8.90->7.28 ms and q22 host group 1.61->1.48 ms. Wave 8 single numeric-key dense-direct/sorted/hash host kernels brought q21 groups to 52.6+59.7 ms and q18 group to 47.8 ms while skipping generated group functions. q1 expression-aggregate string group keeps its generated residual (ratio about 0.211). Wave 16 interleaves dense direct sum/count and count cells with light prefetch (q17 node 1 `122.6 -> 71.9 ms` (`-41.4%`), q13 node 3 `22.0 -> 14.7 ms` (`-33.3%`)) and inlines one-byte string hash/equal for <=2-key generated groups (q1 node 2 `197.8 -> 181.2 ms` (`-8.4%`)).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |

## Verification gates

- Local `make test`, `make test-filc`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`.
- Receipts and profile bound to the final repository digest
  `351b0d05839e53ae84404431c5cef3b81fb77e758491a031d69860f1c04ac3e5`
  and binary SHA-256
  `d074f1dc2036d3e0fca7cb23760d3e69d3bca4c97d4e7f2ef2f2ca152052acb9`.
- `scripts/fullchain_opt.py` emits `rule_dispositions` and a `closure` block;
  the terminal plan has 28 candidate hypotheses (all terminal-dispositioned),
  7 matched candidate rules, 19 matched regimes including
  `filter_host_compare_simd_routed`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.
