---
id: "0169"
title: "Wave 8: typed host single-key group kernels for dense, sorted and hash modes"
status: done
priority: P0
area: [fullchain, group, host-kernels, codegen, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Route single numeric-key groups to dedicated host kernels for dense-direct, sorted and hash modes so generated O0 group functions are skipped and selected group hotspots run on branchless typed loops."
compat: "Extends host group routing to single numeric keys and adds dense-direct, sorted and hash single-key host loops; exact semantics, selections, aggregate neutral values, oracle, receipts and policy inputs are unchanged."
---

# Wave 8: typed host single-key group kernels for dense, sorted and hash modes

## Summary

- Extended `aigen_rel_group_host_only` to route supported single numeric-key
  groups to host kernels and skip generated `rel_group_*` functions. Added
  `lane_group_single_numeric` and `lane_host_group_single_rows` covering
  dense-direct, sorted and hash modes with column COUNT/SUM/MIN/MAX
  aggregates.
- Added tight specialized host loops: dense-direct I32/date keys with
  SUM+COUNT (wide sum input/output) and COUNT-only, selection-aware; sorted
  I32/date keys with SUM-only and same-column MIN/MAX (with or without COUNT),
  branchless min/max updates, selection-aware. Other supported single-key
  shapes keep a typed generic fallback. Dense direct uses the domain slot
  table without a bounds check because the domain span is exact.
- Paired SF2 profile A/B against the Wave 7 binary cuts compile medians
  broadly and improves q21 execution: compile total `359.2 -> 330.5 ms`
  (`-28.7 ms`, `-8.0%`); q21 `25.47 -> 14.54 ms`, q13
  `12.39 -> 5.73 ms`, q2 `24.17 -> 20.28 ms`, q17
  `15.62 -> 11.96 ms`, q18 `12.57 -> 9.05 ms`. Paired execution total
  `10713.5 -> 10672.9 ms` (`-40.7 ms`, `-0.38%`): q21
  `849.0 -> 798.8 ms` and q18 `460.0 -> 457.6 ms`; remaining queries stay
  within about 0.5% mixed layout noise.
- Iteration evidence: a first generic host single-key loop regressed q17
  group from `114.7` to `186.9 ms` and q18 from `53.8` to `100.0 ms`;
  specialized loops with local last-key tracking brought q18 to `47.8 ms`
  and branchless same-column min/max brought q21 groups from `78.0 + 87.6`
  to `52.6 + 59.7 ms`. This supersedes the Wave 3 decision to keep all
  single numeric-key groups on generated kernels.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.142884-0.377681` of DuckDB time (2.65x-7.00x faster); all `<= 0.50`.
  Previous range was `0.143-0.376`.
- Worst is q16 SF1 at `0.377681` (was `0.376242`); q16 SF2 `0.356887`; q1 SF1/SF2 `0.213415` / `0.214807`; q2 `0.299185` / `0.240050`; q3 `0.238745` / `0.238702`; q5 `0.259728` / `0.248709`; q6 `0.168374` / `0.164950`; q7 `0.297696` / `0.301518`; q8 `0.238289` / `0.231291`; q9 `0.256142` / `0.261583`; q10 `0.193532` / `0.185311`; q11 `0.339640` / `0.269649`; q13 `0.183601` / `0.171083`; q17 `0.297641` / `0.296066`; q18 `0.177232` / `0.172213`; q19 `0.161696` / `0.149968`; q20 `0.181989` / `0.173190`; q21 `0.276508` / `0.269333`; q22 `0.256450` / `0.220116`; fastest q15 SF2 `0.142884`.
- SF2 profile suite 22 cases, 0 failures; final profile compile totals
  ``366.8 -> 339.9 ms` (A/B paired medians `359.2 -> 330.5 ms`)`; execute range ``30-1032 ms``.
- Receipts and profile are bound to source digest `059392cfe673dfd1775d63fdeee0ff5b0b8757ff1d61d2b4e5c62932bc5a5d71` and binary
  SHA-256 `32739a5fb452b516be763a7efa19c1beaf6f1722b39cf4f01ce8c582692472fe`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- New `host_single_group_fixture` in `tests/test_rel_kernel.c`: dense
  SUM+COUNT with filter selection and domain profile; sorted COUNT+MIN+MAX
  with selection; sorted same-column MIN+MAX; sorted SUM-only DEC2 result.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                                |
| -------------------------------------------------------------------- | ------------------------------------------------------------------- |
| `src/aigen_rel_lane.c`                                               | Host single numeric-key dense/sorted/hash group kernels and routing |
| `tests/test_rel_kernel.c`                                            | Dense/sorted/minmax/sum host single-key fixtures                    |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Host single-key group rows, closure matrix and receipts             |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths               |
