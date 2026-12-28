---
id: "0180"
title: "Wave 19: branchless host filter compaction"
status: done
priority: P0
area: [fullchain, host-kernels, filter, cache, fair-duel]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Remove per-row selection branches from host string, scalar compare and SSE2 numeric compare/range filter kernels while keeping exact row order and output bounds."
compat: "Exact oracle, selection row order, output rows and error behavior stay unchanged. Unconditional slot stores remain bounded because selected never exceeds the visited row index; input selections, bindings, policy facts, profile schema and the 44-receipt protocol are unchanged."
---

# Wave 19: branchless host filter compaction

## Summary

- The Wave 18 profile left scan at 5776 ms, join 1177 ms, filter 635 ms and
  group 515 ms. Wave 19 targets host filter kernels that still branch per row
  or per SSE2 lane when compacting selected row indexes.
- Host string equality/prefix/suffix, scalar compare and scalar range loops now
  store the candidate at the current output slot and advance only on a match;
  single-byte string equality uses a direct one-byte comparison path. Host SSE2
  int32 compare and range kernels replace the `movemask`/`ctz` loop with four
  branchless lane stores per vector.
- Filter node wins: q10 filter5 `57.4 -> 15.2 ms`
  (`-73.6%`), q21 filter6
  `32.1 -> 13.7 ms` (`-57.3%`),
  q21 filter7 `26.8 -> 6.7 ms`
  (`-75.1%`), q3 filter6
  `27.4 -> 6.4 ms` (`-76.7%`),
  q4 filter3 `26.9 -> 6.6 ms`
  (`-75.6%`), q7 filter6
  `24.3 -> 7.3 ms` (`-70.2%`),
  q20 filter10 `16.7 -> 6.9 ms`
  (`-58.8%`) and q12 filter2
  `19.2 -> 14.3 ms` (`-25.5%`).
- Paired SF2 profile A/B against Wave 18 on core 37: compile totals
  `329.9 -> 330.4 ms` (`+0.15%`),
  execution totals `8254.8 -> 8077.5 ms`
  (`-177.3 ms`, `-2.15%`); q3 executes
  `509.4 -> 480.9 ms` (`-5.60%`), q4
  `397.1 -> 377.4 ms` (`-4.97%`), q7
  `744.7 -> 725.2 ms` (`-2.62%`), q10
  `414.6 -> 371.3 ms` (`-10.43%`), q20
  `311.0 -> 300.8 ms` (`-3.27%`) and q21
  `675.1 -> 631.6 ms` (`-6.44%`).
- Rejected/iterated during Wave 19: routing disjoint or high-match joins to
  host probes regressed q7 (`+130 ms`) and q9 (`+26 ms`); raw string and
  right-column predicate pushdown regressed q12 (`+76 ms`) and only washed q19
  while slowing q6 (`+31 ms`); localized raw field tables regressed q1 all
  columns (`+4%`); scalar SWAR digit conversion regressed q1 DEC2 (`+8%`);
  generic host group expression evaluation regressed q1 group (`+605 ms`);
  extra raw unroll-all and packed slice stores were neutral to slower. All were
  measured and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.100206-0.368007` of DuckDB time (`2.72x-9.98x
  faster`); all `<= 0.50`. Previous range was `0.100-0.375`.
- Worst is `q16 SF1` at `0.368007` (was
  `0.374695`); fastest `q15 SF2` at `0.100206`;
  q1 SF1/SF2 `0.156214` / `0.159018`; q10 SF1/SF2
  `0.148880` / `0.142929`; q21 SF1/SF2 `0.218865` /
  `0.212056`; q3 SF1/SF2 `0.166120` / `0.172442`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `328.7 -> 328.8 ms`; execute range
  `43-774 ms`; scan `5776.1 ->
  5760.7 ms`, join `1177.0 -> 1157.6 ms`,
  filter `634.7 -> 462.8 ms`, group
  `514.9 -> 511.3 ms`.
- Receipts and profile bind source digest `a674cdffe2206de74b982e5cd26d1fc685fac90a7cb3d409c164d5d2320ee45f` and binary SHA-256
  `c566ec5ef61c21837565f3f334235c6ccc4e6115e58bc6a7b3b8dbce2fb03900`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Exact oracles cover all 44 receipts; the branchless stores are bounded by the
  visited row index and preserve selection order for null and non-null input
  selections.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                             | Role                                                                |
| ------------------------------------- | ------------------------------------------------------------------- |
| `src/aigen_rel_host.c`                | Branchless host string/scalar filter loops and SSE2 lane compaction |
| `docs/terminal-state.md`, `README.md` | Closure, digest, table and prose updates                            |
