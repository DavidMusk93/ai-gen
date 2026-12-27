---
id: "0177"
title: "Wave 16: interleaved direct groups, probe-aware join buckets, host conjunctions and inline short string group keys"
status: done
priority: P0
area: [fullchain, host-kernels, join, filter, group, cache, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Cut random cache-line traffic in dense direct groups, right-size join bucket tables for mild probe bias, vectorize multi-leaf host filter conjunctions, and inline one-byte string hash/equality in small-key generated group kernels."
compat: "Exact oracle, grouping first-seen output order, join semantics, filter selection order and errors stay unchanged; host conjunction is limited to top-level AND of i32/date comparisons plus string equality/IN leaves and falls back to existing host or generated filters otherwise. Policy facts, oracle and 44-receipt protocol are unchanged."
---

# Wave 16: interleaved direct groups, probe-aware join buckets, host conjunctions and inline short string group keys

## Summary

- The Wave 15 profile left scan at 5822 ms, join 1364 ms, filter 663 ms and
  group 590 ms. Wave 16 keeps raw parsing fixed and targets cache-line
  traffic and dispatch in the non-scan kernels: direct-domain group cells,
  join bucket sizing, host conjunctions and generated group string keys.
- Dense reused direct groups now keep one interleaved 16-byte sum/count cell
  (or one 4-byte count cell) per domain key and compact first-seen order
  with the existing slots allocation as the seen list; the sum/count loop
  also prefetches the future domain cell. q17 group drops
  `122.6 -> 71.9 ms` (`-41.4%`), q13
  count-only group `22.0 -> 14.7 ms`, and q17
  execute total `464.0 -> 410.3 ms` (`-11.58%`).
- Join buckets stay 2x build rows only when `probe_rows > 2 * build_rows`
  and otherwise use 1.25x before power-of-two rounding. q7 join8 shrinks
  from 8M to 4M buckets (32MB to 16MB) and runs
  `167.5 -> 157.9 ms` (`-5.7%`); probe-heavy
  sparse builds keep 2x because always-1.25x regressed q8/q9/q17 probes by
  `49-60 ms`.
- Host filter compilation now accepts top-level AND facts mixing i32/date
  comparisons (column/column or column/constant) with string equality/IN
  leaves. The numeric mask is evaluated four rows per SSE2 iteration and
  string leaves run only on surviving lanes, preserving selection order;
  q12 filter3 drops `94.7 -> 64.8 ms`
  (`-31.5%`), q12 execute total
  `564.6 -> 535.9 ms` (`-5.09%`). The path reuses
  the existing `filter_host_compare_simd` regime; string-only conjunctions
  were measured and rejected (`q19` filter `+37 ms`).
- Generated group kernels inline one-byte string hash and equality for
  group functions with at most two keys; q1 group drops
  `197.8 -> 181.2 ms` (`-8.4%`) and q1
  execute total `637.6 -> 621.2 ms` (`-2.57%`). A
  three-key group keeps host calls so its compile time is not inflated.
- Paired SF2 profile A/B against Wave 15 on core 37: compile totals
  `326.7 -> 328.5 ms` (`+0.57%`),
  execution totals `8625.6 -> 8529.1 ms`
  (`-96.5 ms`, `-1.12%`); q7
  `758.6 -> 751.5 ms` (`-0.95%`), q13
  `150.8 -> 142.3 ms` (`-5.66%`), q17
  `464.0 -> 410.3 ms` (`-11.58%`).
- Rejected/iterated during Wave 16: raw `MAP_POPULATE` mixed across files
  (`+23 ms` full total), join probe prefetch regressed q8/q9/q17 by
  `15-17 ms`, branchless first-entry probes regressed `8-15 ms`, THP-backed
  accumulator was flat, `early-cse`/`gvn` pipelines traded compile for
  noise, always-1.25x buckets and string-only conjunctions regressed, and
  string-filter prefetch was neutral/small. All were measured and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.102370-0.350683` of DuckDB time (`2.85x-9.77x
  faster`); all `<= 0.50`. Previous range was `0.102-0.355`.
- Worst is `q16 SF1` at `0.350683` (was
  `0.355049`); fastest `q14 SF2` at `0.102370`;
  q1 SF1/SF2 `0.157962` / `0.161683`; q7 SF1/SF2
  `0.243275` / `0.252424`; q12 SF1/SF2
  `0.150711` / `0.150879`; q13 SF1/SF2
  `0.169415` / `0.157845`; q17 SF1/SF2
  `0.217818` / `0.215039`; q19 SF1/SF2
  `0.139081` / `0.136816`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `327.6 -> 342.8 ms`; execute range
  `51-815 ms`; scan `5821.7 ->
  5897.7 ms`, join `1363.8 -> 1327.9 ms`,
  filter `663.0 -> 647.7 ms`, group
  `590.0 -> 520.0 ms`.
- Receipts and profile bind source digest `d7a7eefd0d66503b742fab95a33d7ec56a18f462a1a7160b80c93338f465c519` and binary SHA-256
  `7ed91182d657ca317ee9ad0c3cd0a08a3ff63290d3a929b87ccaaab6645666bc`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Unit fixtures cover mild-probe join buckets and numeric+string host
  conjunction compilation/application with selection mapping; existing
  rel reference tests and exact oracles cover q1/q7/q12/q13/q17.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                          | Role                                                                   |
| -------------------------------------------------- | ---------------------------------------------------------------------- |
| `src/aigen_rel_lane.c`                             | Interleaved direct SUM+COUNT/COUNT cells, seen-order compact, prefetch |
| `src/aigen_rel_policy.c`                           | 2x only above 2x probe bias, else 1.25x join buckets                   |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c` | Multi-leaf conjunction compile and SSE2 masked apply                   |
| `src/aigen_rel_codegen.c`                          | Inline one-byte string hash/equal for <=2-key group kernels            |
| `tests/test_rel.c`                                 | Mild-probe bucket and host conjunction unit fixtures                   |
| `docs/terminal-state.md`, `README.md`              | Closure, digest, table and prose updates                               |
