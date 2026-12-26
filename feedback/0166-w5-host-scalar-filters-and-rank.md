---
id: "0166"
title: "Wave 5: host scalar filter kernels and ranked radix top-N"
status: done
priority: P0
area: [fullchain, filter, topn, codegen, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Run single-column numeric comparison and top-level LIKE filters on typed host loops to skip generated filter kernels, and rank string top-N sort keys for stable radix sorting instead of repeated fallback string comparisons."
compat: "Adds a host scalar filter module shared by codegen and lane, skips generated filter functions for admitted single-column comparisons and LIKE filters, and changes cached full top-N sorting to string-rank plus stable radix sort; exact oracle, same-input fair receipts and compound predicate fallbacks are unchanged."
---

# Wave 5: host scalar filter kernels and ranked radix top-N

## Summary

- Added typed host scalar filter kernels in `include/aigen_rel_host.h`
  and `src/aigen_rel_host.c` for single-column numeric comparisons
  (i32/i64/date/dec, column-constant or column-column, swapped constant
  operands) and top-level or negated LIKE filters. Codegen skips emitting
  `rel_filter_*` for admitted nodes and the lane uses the host path on every
  normal, fused-scan and chain-filter call site.
- Filter loops hoist column pointers, storage width and constants out of the
  row loop and split dense versus selection inputs. Paired SF2 profile A/B
  medians on core 37: q1 filter1 29.4 -> 8.5 ms, q3 filters 21.8/48.1 ->
  14.8/31.9 ms, q4 filter3 75.4 -> 54.7 ms, q12 filter2 38.5 -> 31.6 ms,
  q21 filters 76.0/14.6 -> 55.1/10.3 ms; paired totals q1 863.4 -> 845.2 ms,
  q3 744.2 -> 716.0 ms, q4 575.5 -> 553.3 ms, q12 703.2 -> 694.7 ms,
  q16 108.4 -> 100.4 ms, q21 1006.4 -> 965.2 ms, q22 89.6 -> 88.3 ms.
- Compound host filters were rejected after paired measurement: same-column
  numeric ranges regressed fused filters by about 3-5 ms, and a general
  numeric conjunction regressed q6 raw-candidate verification by about
  3.2 ms. Those shapes stay on generated kernels; codegen and lane share the
  same compile predicate.
- Full cached top-N now ranks string sort-key columns by lexicographic
  content (hash dedup plus unique-value merge sort), replaces string keys
  with ranks, and stable radix-sorts cached rows over signed numeric keys
  with min/max offsets and descending transforms. This removes per-comparison
  string fallback and merge-sort row copies; q16 top-N drops from 9.29 ms to
  2.81 ms in the final profile (paired A/B 9.4 -> 2.8 ms).
- SF2 profile compile totals across the 22 queries drop from
  402.3 ms to 385.4 ms as evaluated filter
  functions are no longer emitted.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.141232-0.384703` of DuckDB time (2.60x-7.08x
  faster); all `<= 0.50`. Previous range was `0.140-0.418`.
- Worst is q16 SF1 at `0.384703` (was `0.418402`);
  q1 SF1/SF2 `0.213740` / `0.214814`; q3 SF1/SF2
  `0.249704` / `0.250302`; q4 SF1/SF2 `0.239836` / `0.234689`;
  q12 SF1/SF2 `0.187557` / `0.191049`; q16 SF1/SF2
  `0.384703` / `0.373626`; q21 SF1/SF2 `0.310532` /
  `0.320069`; q22 SF1/SF2 `0.263141` / `0.224301`.
- SF2 profile suite 22 cases, 0 failures; final profile q16 compile
  8.68 ms, execute 91.89 ms, top-N
  2.81 ms; q1 filter 8.33 ms; q3 filters
  13.90+25.25 ms; q4 filter 51.16 ms; q21 filters
  52.31+9.41 ms.
- Receipts and profile are bound to source digest `0face8bbd3096365f1681f19100fe426381f4758bddb440d95da62de0fc5eca5` and binary
  SHA-256 `04aa1e58566a2cbab0fcf81801980ff6e9c40c5c47a9bd444cd72c7e5bba38bb`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- New unit coverage in `tests/test_rel.c`: host filter i32 signed compare,
  selection physical mapping, swapped i64 operands, negated LIKE, compound
  predicate rejection; ranked cached top-N with string ranks, signed wide
  keys, descending keys and stable ties.
- `code-lint` 0 findings on changed files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                                |
| -------------------------------------------------------------------- | ------------------------------------------------------------------- |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c`                   | Host scalar filter compile/apply for numeric compares and LIKE      |
| `include/aigen_rel_lane.h`, `src/aigen_rel_lane.c`                   | Route host filters across normal, fused and chain filter call sites |
| `src/aigen_rel_codegen.c`                                            | Skip generated filter kernels when a host filter is admitted        |
| `src/aigen_rel.c`                                                    | Lexicographic string ranking and stable radix sort for cached top-N |
| `Makefile`, `tests/test_rel.c`                                       | Build host module and verify host filter / ranked top-N behavior    |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Host filter and top-N policy rows, closure matrix and receipts      |
| `docs/native-fullchain.md`, `README.md`                              | Refreshed fair table, range, digest and receipt paths               |
