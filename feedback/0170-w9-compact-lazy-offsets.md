---
id: "0170"
title: "Wave 9: adaptive compact lazy row-offset materialization"
status: done
priority: P0
area: [fullchain, raw-source, lazy-materialization, policy, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Skip per-row lazy slice stores on low-selectivity scans by recording row start offsets and decoding selected fields from mapped TSV text in one multi-column pass."
compat: "Compact lazy is an adaptive refinement of the existing lazy payload path; eager/classic-lazy decode loops, exact semantics, selection vectors, oracle, receipts and policy inputs are unchanged."
---

# Wave 9: adaptive compact lazy row-offset materialization

## Summary

- Added compact lazy mode in the raw tile reader:
  `aigen_raw_tile_set_lazy_compact` marks deferred numeric/date fields as
  storage-skipped and records only one row start offset per row in reusable
  `row_offsets`; tiles expose `compact_lazy`, `field_count`, `row_offsets` and
  `column_field` metadata while typed slices are still used on the first sample
  tile.
- Added `aigen_raw_tile_decode_selected_multi` to scan each selected row once
  and decode all requested deferred fields into sparse row-indexed buffers or
  dense output offsets. Non-compact tiles keep the Wave 7 per-column slice
  decode loop unchanged; compact tiles fall back to per-column decode on
  duplicate field targets.
- Added policy `aigen_rel_policy_scan_lazy_compact_admit`: compact lazy is
  admitted only when the existing lazy admission holds and the sample pass rate
  is `<= sampled_rows / 8` (12.5%); higher-selectivity lazy scans keep slice
  lazy. Wired both the fused scan/filter and deferred chain paths to the
  multi-target decode API.
- Added profile fact `lazy_compact` and framework facts
  `lazy_compact_nodes`/`lazy_compact_rows`/`lazy_compact_present` with regime
  `scan_lazy_compact_offsets`; `scan_payload_late_materialization` disposition
  records the adaptive split.
- Paired SF2 profile A/B against the Wave 8 binary keeps compile totals flat
  (`330.1 -> 330.2 ms`, `+0.1 ms`) and cuts execution totals
  `10672.3 -> 10546.4 ms` (`-125.9 ms`, `-1.18%`): q19
  `489.1 -> 448.4 ms` (`-8.32%`), q14 `323.3 -> 291.9 ms` (`-9.72%`),
  q15 `318.4 -> 301.2 ms` (`-5.39%`), q12 `689.4 -> 679.0 ms`
  (`-1.52%`), q4 `537.1 -> 528.8 ms` (`-1.55%`), q10
  `482.9 -> 475.8 ms` (`-1.49%`), q5 `651.5 -> 645.6 ms` (`-0.90%`)
  and q20 `409.0 -> 404.3 ms` (`-1.15%`); remaining queries stay within
  about 1% mixed layout noise (q17 `+0.94%`, q16 `+0.83%`, q21 `+0.50%`).
- Iteration evidence: an always-compact single-column rescan saved 26-34 ms
  on scan parse nodes but regressed total execution q7 `962 -> 1145 ms`
  (`+183 ms`), q10 `475 -> 543 ms` (`+67 ms`), q20 `406 -> 476 ms`
  (`+70 ms`) and q3 `668 -> 763 ms` (`+95 ms`); adding single-pass
  multi-column decode cut those regressions (`q7 +100`, `q20 +30`,
  `q3 +66` in the next paired pass) while keeping q14/q15/q19 wins. The
  adaptive 1/8 threshold plus restoring the Wave 8 non-compact decode path
  and eliminating a per-field lazy branch in eager tile storage removed the
  remaining lazy-scan regressions.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.129522-0.375808` of DuckDB time (`2.66x-7.72x faster`); all
  `<= 0.50`. Previous range was `0.143-0.378`.
- Worst is q16 SF1 at `0.375808` (was `0.377681`); q16 SF2 `0.367592`;
  q14 SF1/SF2 `0.135095` / `0.129522`; q15 SF1/SF2 `0.140131` /
  `0.135264`; q19 SF1/SF2 `0.150137` / `0.145257`; q12 SF1/SF2
  `0.188033` / `0.190853`; q10 `0.190541` / `0.183102`; q20
  `0.180543` / `0.170388`; fastest q14 SF2 `0.129522`.
- SF2 profile suite 22 cases, 0 failures; final single-run profile compile
  totals `339.9 -> 337.9 ms` (A/B paired medians `330.1 -> 330.2 ms`);
  execute range `29-1021 ms`; profile records 14 compact lazy scan nodes
  covering `59,383,312` rows across q2/q4/q8/q9/q10/q12/q14/q15/q16/q17/
  q19/q20/q22, and q14/q15/q19 scan parse nodes drop
  `262.9 -> 226.7`, `263.5 -> 233.6` and `345.0 -> 291.5 ms`.
- Receipts and profile are bound to source digest
  `b63ecf7c975b5560209c1bdf1b4df6b81833ce0a2d3f4df2bf8c7d4cc4c63918`
  and binary SHA-256
  `6f92f1039c07ad441aded387f02bd7512be45b5d18b4508eab106536bb6e5f52`.
- Terminal plan: 28 candidate hypotheses, 7 matched rules, 16 matched
  regimes including `scan_lazy_compact_offsets`, `closure.terminal=true`,
  `closure.registry_complete=true`, `closure.open_rules=[]`, and
  `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, framework 18 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New compact lazy fixtures in `tests/test_raw.c`: metadata/mask validation,
  sparse/dense single and multi-column decode, CRLF/empty-string last field,
  duplicate/error propagation and deferred payload validation. New compact
  lane fixture in `tests/test_rel_kernel.c`: low-selectivity fused scan/filter
  exact digest and `lazy_compact=1` profile.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                   |
| -------------------------------------------------------------------- | ------------------------------------------------------ |
| `include/aigen_raw.h`, `src/aigen_raw.c`                             | Compact lazy offsets and multi-column selected decode  |
| `src/aigen_rel_lane.c`, `src/aigen_rel_policy.c`                     | Adaptive admission and lane multi-target decode wiring |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | Compact lazy profile fact                              |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | Compact lazy facts, regime, disposition and tests      |
| `tests/test_raw.c`, `tests/test_rel.c`, `tests/test_rel_kernel.c`    | Raw/API/policy/lane compact fixtures                   |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Compact lazy policy row, regime, closure and receipts  |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range, digest and receipt paths  |
