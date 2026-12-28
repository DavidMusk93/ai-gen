---
id: "0182"
title: "Wave 21: vectorized host conjunctions and narrower string filters"
status: done
priority: P1
area: [fullchain, host-kernels, filter, codegen, cache, fair-duel]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Pre-resolve host conjunction leaves and vectorize eight rows per iteration; compare short string literals with one masked 64-bit load and group same-column OR equality over padded raw mappings."
compat: "Exact oracle, selection order, rows and error behavior stay unchanged. Literal lengths above eight bytes keep the existing chunk path; grouped OR only applies to same-column EQ constants no wider than eight bytes. Policy facts, profile schema and the 44-receipt protocol are unchanged."
---

# Wave 21: vectorized host conjunctions and narrower string filters

## Summary

- Wave 20 left generated string filters and host conjunctions with repeated
  per-vector leaf setup. Wave 21 pre-resolves host conjunction columns and
  constants outside the row loop, processes eight rows per iteration, emits one
  masked 64-bit load for short string EQ literals, and folds same-column OR
  equality into one word load plus length-masked comparisons.
- Node wins: q12 filter3 `62.4 -> 54.4 ms`
  (`-12.8%`), q19 filter2
  `49.5 -> 41.4 ms` (`-16.4%`) and
  q7 filter11 `14.8 -> 13.1 ms`
  (`-11.7%`).
- Paired SF2 profile A/B against Wave 20 on core 37: compile totals
  `321.2 -> 318.4 ms` (`-0.85%`),
  execution totals `7992.5 -> 7974.7 ms`
  (`-17.8 ms`, `-0.22%`); q12 executes
  `521.7 -> 512.2 ms` (`-1.83%`), q19
  `356.7 -> 347.2 ms` (`-2.67%`) and q7
  `707.9 -> 710.9 ms` (`+0.43%`).
- Rejected/iterated during Wave 21: flat host group expression evaluation
  regressed q1 group (`+342 ms`); value memoization caches for DEC2/date fields
  regressed q1 all (`+28%`, cache-latency bound); date pair-table parse and
  scalar date/SWAR variants were neutral to slower; packed type+target field
  dispatch regressed raw parsing (`+6%`); delimiter loop 2x/4x unrolling
  regressed `+2%`; branchless sorted group updates were mixed (q18 `+4 ms`,
  q21 `-2 ms`); direct join copy groups only paid off with wider direct domains
  that allocate 48 MB arrays and were dropped for memory-power discipline;
  branchless host join filter compaction was mixed; join-probe prefetch was
  neutral to worse; 4096-row scan tiles were mixed; THP advice on raw mappings
  was neutral. All were measured and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.095598-0.369668` of DuckDB time (`2.71x-10.46x
  faster`); all `<= 0.50`. Previous range was `0.101-0.365`.
- Worst is `q16 SF1` at `0.369668` (was
  `0.364837`); fastest `q14 SF2` at `0.095598`;
  q12 SF1/SF2 `0.143122` / `0.143990`; q19 SF1/SF2
  `0.119378` / `0.112798`; q7 SF1/SF2 `0.228680` /
  `0.236412`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `329.9 -> 317.5 ms`; execute range
  `43-772 ms`; scan `5716.0 ->
  5690.3 ms`, join `1147.4 -> 1152.5 ms`,
  filter `383.5 -> 355.8 ms`, group
  `500.0 -> 508.1 ms`.
- Receipts and profile bind source digest `351b0d05839e53ae84404431c5cef3b81fb77e758491a031d69860f1c04ac3e5` and binary SHA-256
  `d074f1dc2036d3e0fca7cb23760d3e69d3bca4c97d4e7f2ef2f2ca152052acb9`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `filter_host_compare_simd_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Exact oracles cover all 44 receipts; q12/q19/q7 filter outputs match
  reference rows and digests.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                             | Role                                                                 |
| ------------------------------------- | -------------------------------------------------------------------- |
| `src/aigen_rel_host.c`                | Pre-resolved eight-row SSE2 host conjunction loops                   |
| `src/aigen_rel_codegen.c`             | Short literal masked word compares and grouped same-column string OR |
| `docs/terminal-state.md`, `README.md` | Closure, digest, table and prose updates                             |
