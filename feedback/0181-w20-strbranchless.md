---
id: "0181"
title: "Wave 20: branchless string filters, padded raw mappings and cached expressions"
status: done
priority: P0
area: [fullchain, raw-scan, host-kernels, filter, cache, fair-duel]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Pad raw mappings for branchless constant string equality in generated filters, cache same-block codegen expressions, and compact remaining filter selections without per-row branches."
compat: "Exact oracle, selection order, output rows, error behavior and mapping lifetimes stay unchanged. Raw mappings reserve one readable zero tail page; generated literal compares stay masked by the length predicate, and the existing two-branch path handles literals longer than 64 bytes. Policy facts and the 44-receipt protocol are unchanged."
---

# Wave 20: branchless string filters, padded raw mappings and cached expressions

## Summary

- The Wave 19 profile left scan at 5760.7 ms, join 1157.6 ms, filter 462.8 ms
  and group 511.3 ms. Wave 20 targets generated string filter control flow,
  repeated same-block expression emission and remaining branchy selection
  output.
- Raw file mappings now reserve one readable zero page past EOF. Generated
  constant string equality compares up to 64 literal bytes unconditionally and
  masks the result with the length predicate, removing compare/merge branches;
  literals above 64 bytes keep the existing branch path. Codegen caches
  same-block expressions keyed by expression index, row value and side, and
  top-level string AND predicates compile branchlessly. Host four-byte
  conjunction literals compare a precomputed word, and LIKE plus generated
  filter selection loops use branchless compaction.
- Filter wins: q19 filter2 `108.6 -> 49.5 ms`
  (`-54.4%`), q7 filter11
  `32.0 -> 15.0 ms` (`-53.1%`),
  q12 filter3 `63.2 -> 62.6 ms`
  (`-1.0%`) and q1 group2
  `180.0 -> 176.1 ms` (`-2.2%`).
- Paired SF2 profile A/B against Wave 19 on core 37: compile totals
  `328.6 -> 320.9 ms` (`-2.36%`),
  execution totals `8069.2 -> 7983.9 ms`
  (`-85.2 ms`, `-1.06%`); q19 executes
  `416.1 -> 356.0 ms` (`-14.45%`), q7
  `726.2 -> 711.4 ms` (`-2.03%`), q1
  `609.7 -> 607.1 ms` (`-0.42%`) and q12
  `520.7 -> 520.9 ms` (`+0.03%`).
- Rejected/iterated during Wave 20: probe-heavy direct join domains regressed
  q7 join9 (`+43 ms`) and join10 (`+54 ms`); wider 16M direct domains gained
  only about `10 ms` on q7/q21 while allocating 48 MB arrays and were dropped
  for memory-power discipline; host lookahead prefetch in filtered join probes
  regressed q8 (`+16 ms`), q9 (`+14 ms`) and q17 (`+17 ms`); MAP_POPULATE
  prefaulting shifted page faults into open and regressed q12 total (`+30 ms`);
  pure string conjunctions on host stayed `+35 ms` behind generated code;
  scalar date parsing regressed q1 (`+35 ms`); raw field-table localization,
  scalar SWAR digits, switch dispatch and extra unroll/packed slices were
  neutral to slower; LLVM O1 regressed q1 group (`+24 ms`). All were measured
  and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.101133-0.364837` of DuckDB time (`2.74x-9.89x
  faster`); all `<= 0.50`. Previous range was `0.100-0.368`.
- Worst is `q16 SF1` at `0.364837` (was
  `0.368007`); fastest `q14 SF2` at `0.101133`;
  q1 SF1/SF2 `0.158767` / `0.158138`; q19 SF1/SF2
  `0.122646` / `0.116044`; q7 SF1/SF2 `0.230018` /
  `0.237625`; q12 SF1/SF2 `0.144156` / `0.145725`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `328.8 -> 329.9 ms`; execute range
  `42-777 ms`; scan `5760.7 ->
  5716.0 ms`, join `1157.6 -> 1147.4 ms`,
  filter `462.8 -> 383.5 ms`, group
  `511.3 -> 500.0 ms`.
- Receipts and profile bind source digest `4716c975567158f3c354a8b59597c5a2c0e3967a363db28ba71691acb77d5ad4` and binary SHA-256
  `22df7653826dedaef847bea5676212a4dddd25c4eca7b38208138b8804053a0a`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Fil-C and exact oracles cover padded mapping reads, branchless literal
  compares, selection order and all 44 receipts; literals above 64 bytes keep
  the branch path.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                          | Role                                                                    |
| -------------------------------------------------- | ----------------------------------------------------------------------- |
| `src/aigen_raw.c`                                  | Padded raw mapping with readable zero tail page and matching cleanup    |
| `src/aigen_rel_codegen.c`                          | Branchless literal equality, expression cache, top-level AND, selection |
| `src/aigen_rel_host.c`, `include/aigen_rel_host.h` | Four-byte conjunction literal word compare                              |
| `src/aigen_rel.c`                                  | Branchless LIKE selection compaction                                    |
| `docs/terminal-state.md`, `README.md`              | Closure, digest, table and prose updates                                |
