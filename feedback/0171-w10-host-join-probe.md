---
id: "0171"
title: "Wave 10: sampled host single fixed-width inner join probe"
status: done
priority: P0
area: [fullchain, join, host-kernel, policy, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Run sparse-match single fixed-width inner join probes on a host hash loop with width-grouped output copies while keeping high-match joins on generated JIT probes."
compat: "Host probe uses the same hash layout as generated probes and host join builds; exact semantics, selection vectors, oracle, receipts and policy inputs are unchanged."
---

# Wave 10: sampled host single fixed-width inner join probe

## Summary

- Added a host hash-probe path for single fixed-width numeric/date key inner
  joins in `src/aigen_rel_lane.c`. The host probe reuses the generated hash
  layout (`slots[hash & mask]` plus `build_next[entry-1]`), walks duplicate
  build keys in chain order and applies `build_sel` on each match.
- Output columns are compiled once into 4/8-byte width groups by source side;
  matched rows copy left/right 4-byte values directly and 8-byte values with
  `memcpy`, while the probe loop is specialized for wide/narrow keys and
  selected/unselected input rows.
- Added policy `aigen_rel_policy_join_host_probe_admit`: standalone and chain
  joins sample up to 256 probe rows and route to the host probe only when
  matched rows are `<= sampled_rows / 3` (one third); empty samples and
  higher-match probes keep the generated JIT probe.
- Added profile fact `join_host_probe` and framework facts
  `join_host_probe_nodes`/`join_host_probe_rows`/`join_host_probe_present`
  with regime `join_host_probe_routed`; `small_build_domain_probe` disposition
  records the sparse-match host probe split.
- Paired SF2 profile A/B against the Wave 9 binary keeps compile totals near
  flat (`330.1 -> 330.7 ms`, `+0.6 ms`) and cuts execution totals
  `10520.1 -> 10439.7 ms` (`-80.4 ms`, `-0.76%`): q17
  `576.8 -> 552.1 ms` (`-4.28%`), q8 `705.1 -> 682.9 ms` (`-3.15%`),
  q9 `1023.3 -> 1006.1 ms` (`-1.69%`), q3 `664.4 -> 647.6 ms`
  (`-2.52%`), q5 `646.4 -> 635.2 ms` (`-1.74%`), q10
  `474.9 -> 465.5 ms` (`-1.99%`), q11 `65.6 -> 62.4 ms` (`-4.89%`)
  and q2 `57.6 -> 56.6 ms` (`-1.73%`). Host-probe join nodes alone save
  about `108.6 ms`; mixed scan-layout noise leaves q20 `+10.1 ms`, q1
  `+5.7 ms`, q12 `+5.1 ms` and other queries near 1%.
- Profile records 27 host-probe join nodes covering `69,046,747` probe rows
  across q2/q3/q5/q8/q9/q10/q11/q12/q15/q17/q18/q19/q20/q21. High-match
  joins (including q7 join8/9/10, q5 join9 and q21 join12) sample above one
  third and stay on generated probes; semi/anti joins remain outside this
  inner-join host path.
- Iteration evidence: staged/two-pass raw tile parse regressed q3 `+89 ms`,
  q9 `+86 ms`, q21 `+54 ms`, q8 `+37 ms`, q5 `+42 ms`, q14 `+17 ms` and
  q15 `+12 ms`; standalone single-key direct hash fallback regressed q17
  join5 `104.8 -> 124.4 ms` and q16 join5 `6.9 -> 17.0 ms`; unsampled
  host inner probes with per-cell switch copies regressed q7 join8/9/10 by
  `+57/+29/+38 ms` before width-grouped copies and matched-fraction sampling
  recovered the sparse-match wins without high-match regressions.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.131068-0.382339` of DuckDB time (`2.62x-7.63x faster`); all
  `<= 0.50`. Previous range was `0.129522-0.375808`.
- Worst is q16 SF1 at `0.382339` (was `0.375808`); q16 SF2 `0.361523`;
  q17 SF1/SF2 `0.284857` / `0.284793`; q8 SF1/SF2 `0.229793` /
  `0.222665`; q3 SF1/SF2 `0.232976` / `0.226480`; q10 SF1/SF2
  `0.187107` / `0.179105`; q11 SF1/SF2 `0.322629` / `0.256952`; q14
  SF1/SF2 `0.137171` / `0.131068`; q15 SF1/SF2 `0.141792` / `0.136876`;
  fastest q14 SF2 `0.131068`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `337.9 -> 329.8 ms` (A/B paired medians `330.1 -> 330.7 ms`);
  execute range `29-1006 ms`; profile records 27 host-probe join nodes
  covering `69,046,747` probe rows.
- Receipts and profile are bound to source digest
  `31f5cbc86877b302b37f928e02ca695fab86bbc80716e79bc9afb101749cb80d`
  and binary SHA-256
  `b525ceb524986c1be4460c9baa87a788ebb3db84c6084e6de2ac45dcb6756244`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules, 17
  matched regimes including `join_host_probe_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, and `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, framework 19 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New policy boundary assertions in `tests/test_rel.c`: 85 of 256 matches
  admitted, 86 of 256 rejected, empty sample rejected. New framework test
  `test_join_host_probe_regime` verifies profile facts and regime matching;
  all 44 refreshed exact receipts and oracle checks cover duplicate-key and
  selection semantics.
- `code-lint` 0 findings on changed C/Python files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                    |
| -------------------------------------------------------------------- | ------------------------------------------------------- |
| `include/aigen_rel_lane.h`, `src/aigen_rel_lane.c`                   | Host join probe storage, width groups, sampled dispatch |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`               | Sparse-match admission policy (`<= 1/3` sample)         |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | `join_host_probe` profile fact and JSON field           |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | Host probe facts, regime, disposition and tests         |
| `tests/test_rel.c`                                                   | Policy boundary assertions                              |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Host probe policy row, regime, closure and receipts     |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths   |
