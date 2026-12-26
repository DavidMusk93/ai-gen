---
id: "0167"
title: "Wave 6: host project kernels and single-column string comparison filters"
status: done
priority: P0
area: [fullchain, project, filter, codegen, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Move column/constant/substring/arithmetic projections to typed host column loops and add tight single-column string comparison/prefix/suffix host filters so generated project and filter kernels are skipped."
compat: "Extends the host scalar module with project kernels and single-column string filters shared by codegen and lane; exact oracle, same-input fair receipts and compound predicate fallbacks are unchanged."
---

# Wave 6: host project kernels and single-column string comparison filters

## Summary

- Added host project compilation/application in `include/aigen_rel_host.h`
  and `src/aigen_rel_host.c`: column copies, typed constants, substrings and
  numeric expressions (ADD/SUB/MUL/DIV_F64/DATE_YEAR) run on host column loops
  with selection-aware row mapping, and codegen skips `rel_project_*` for all
  admitted project nodes.
- Added tight host filter kernels for single-column string equality,
  inequality, prefix and suffix comparisons; codegen and lane share the same
  compile predicate and skip `rel_filter_*` for admitted shapes.
- Paired SF2 profile A/B medians drop compile time across the suite:
  q1 `11.29 -> 9.18 ms`, q2 `25.48 -> 24.01 ms`, q3 `14.45 -> 11.94 ms`,
  q5 `21.88 -> 20.59 ms`, q8 `28.51 -> 24.29 ms`, q10 `18.17 -> 16.74 ms`,
  q11 `19.02 -> 16.49 ms`, q14 `11.29 -> 10.39 ms`, q17
  `16.80 -> 15.63 ms`, q20 `23.15 -> 19.40 ms`, q21
  `28.35 -> 25.58 ms`, q22 `17.98 -> 16.28 ms`. SF2 profile compile totals
  across all 22 queries drop `385.4 -> 359.1 ms`.
  Execution remains neutral within paired noise.
- Rejected after paired measurement: a generic boolean clause interpreter for
  string predicates (q12 filter `+202 ms`, q19 filter `+112 ms`, q16 filter
  `+14 ms`), a same-column range host loop (orders-side fused filters
  regressed 2-4 ms), and a multi-key last-row group cache (q16 group7
  `+1.3 ms` offsetting group8 `-1.5 ms` and q4 group `+1.0 ms`).

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.138594-0.376159` of DuckDB time (2.66x-7.22x
  faster); all `<= 0.50`. Previous range was `0.141-0.385`.
- Worst is q16 SF1 at `0.376159` (was `0.384703`);
  q1 SF1/SF2 `0.209266` / `0.211122`; q2 SF1/SF2
  `0.329298` / `0.262937`; q3 `0.245944` / `0.248051`; q10
  `0.197729` / `0.191304`; q11 `0.348733` / `0.304324`;
  q16 `0.376159` / `0.371444`; q17 `0.360581` / `0.341642`;
  q20 `0.185860` / `0.178646`; q21 `0.305786` / `0.315740`;
  q22 `0.255568` / `0.215740`.
- SF2 profile suite 22 cases, 0 failures; final profile compile totals
  385.4 -> 359.1 ms; q11 compile
  19.10 -> 16.43 ms, q2
  25.48 -> 23.88 ms, q20
  23.11 -> 19.43 ms, q21
  28.40 -> 25.83 ms, q22
  18.11 -> 16.16 ms.
- Receipts and profile are bound to source digest `01c80cd74da2cd552be57c8c97c1b21ae9a443bd3437ad11bd86e47186f76c3c` and binary
  SHA-256 `eace92c3b030decedc9be533ac177d0e63c30ab637f8d8fd38ad3cb38ba729f2`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- New unit coverage in `tests/test_rel.c`: host project column/constant/
  substring/numeric expression application with selection mapping; host string
  equality/inequality/prefix/suffix filter compilation and row selection.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                              |
| -------------------------------------------------------------------- | ----------------------------------------------------------------- |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c`                   | Host project kernels and single-column string comparison filters  |
| `include/aigen_rel_lane.h`, `src/aigen_rel_lane.c`                   | Route host project execution and free host project state          |
| `src/aigen_rel_codegen.c`                                            | Skip generated project and filter kernels when host kernels apply |
| `tests/test_rel.c`                                                   | Host project and string filter unit coverage                      |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Host project/string filter rows, closure matrix and receipts      |
| `docs/native-fullchain.md`, `README.md`                              | Refreshed fair table, range, digest and receipt paths             |
