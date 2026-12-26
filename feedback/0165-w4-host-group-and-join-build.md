---
id: "0165"
title: "Wave 4: typed inline host group kernels, normal-side host join builds and raw eligibility facts"
status: done
priority: P0
area: [fullchain, group, join, codegen, framework, fair-duel]
created: 2026-12-26
updated: 2026-12-26
target_gain: "Cut host group per-row hash/key-compare call overhead, route single fixed-width column join builds to host kernels with the generated probe layout, and record raw-predicate eligibility/column facts to remove false candidate hypotheses."
compat: "Adds a host join-build predicate and exact-layout host hash fill, inlines typed host group key hashing/equality and aggregation loops, adds profile raw_eligible/raw_columns facts and gates the scan_raw_predicate_pushdown rule on eligible multi-column nodes; exact oracle and same-input fair receipts unchanged."
---

# Wave 4: typed host group kernels, host join builds and raw eligibility facts

## Summary

- Typed inline host group kernels remove per-row key-struct initialization and
  host calls to `aigen_rel_hash_bytes`/`aigen_rel_key_equal`, hoist key/aggregate
  metadata out of the row loop and update typed outputs directly. Paired A/B
  profile medians: q16 host groups 17.24+12.99 -> 16.42+11.50 ms, q4 host
  group 8.90 -> 7.28 ms, q22 host group 1.61 -> 1.48 ms.
- Single fixed-width column join keys on the normal build side use a host hash
  build that matches the generated probe layout exactly (FNV-xorshift hash,
  selection-aware build rows, slots/next encoding); codegen and lane skip the
  generated build kernel. Paired A/B profile totals: q16 113.33 -> 110.42 ms
  (compile 11.30 -> 10.17, execute 100.36 -> 98.55), q2 94.07 -> 87.42 ms
  (compile 29.95 -> 25.44), q11 98.43 -> 95.85 ms (compile 21.18 -> 19.07),
  q22 92.16 -> 90.03 ms (compile 21.30 -> 19.16).
- Rejected swapped build host routing: using the host build for the swapped
  semi/anti chain on q4 shifted the shared streamed probe kernel and regressed
  join4 from about 72.3 to 75.2 ms (about 3.5 ms); the final predicate keeps
  the generated swapped build kernel and only host-builds the normal side.
  q4 still improves from compile 12.86 -> 11.66 ms and host group 8.90 ->
  7.28 ms with join4 back at about 71.8 ms.
- Profile records `raw_eligible` and `raw_columns` for fused/tiled scans.
  Across the final SF2 suite 14 scan nodes are raw-eligible: 13 are rejected
  single-column shapes and one (q6) is the admitted three-column fast filter;
  15 string/OR predicate nodes report `raw_eligible=0`.
- `scan_raw_predicate_pushdown` now requires
  `raw_eligible_multi_column_nodes > 0`, eliminating all 16 previous false
  candidate hypotheses. The terminal plan has 26 candidate hypotheses (was
  43), 5 matched rules, `open_rules=[]`, `closure.terminal=true`, and
  `next_action=hold_or_extend_measurement`; q16 compile share dropped below
  0.10 so codegen compile hypotheses remain only on q2/q11/q22.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.139861-0.418402` of DuckDB time; all `<= 0.50`.
- Worst is q16 SF1 at `0.418402` (was `0.434145`), q16 SF2 `0.397485`
  (was `0.413597`); q2 SF1/SF2 `0.342210` / `0.274437`; q11 SF1/SF2
  `0.372103` / `0.314258`; q22 SF1/SF2 `0.269402` / `0.224277`.
- q4 SF1/SF2 `0.250303` / `0.245161`; q17 SF1/SF2 `0.362035` / `0.343498`;
  q13 SF1/SF2 `0.220069` / `0.200148`; q19 SF2 `0.156500`.
- SF2 profile suite 22 cases, 0 failures; final profile q16 compile 10.14 ms,
  execute 97.33 ms, host groups 16.11 + 11.33 ms; q2 compile 25.72 ms,
  q11 18.88 ms, q22 18.96 ms, q4 11.64 ms.
- Receipts and profile are bound to source digest
  `290d1f782f1954166844368717f91fe0314917187a5d07789b80953eed132e16`
  and binary SHA-256
  `ff63f829f199314ba0cd7101b25cc82e14912639394496036b1ec4721aae1eec`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests.
- Remote `test_rel_kernel`, `test_rel`, profile runner.
- New kernel coverage: host group fixture now runs over a filter selection
  with COUNT/SUM/MIN/MAX aggregates; host join build fixture covers a filtered
  probe-heavy integer-key inner join with generated probe.
- `code-lint` 0 findings on changed files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                                                            | Role                                                                   |
| -------------------------------------------------------------------- | ---------------------------------------------------------------------- |
| `include/aigen_rel_exec.h`                                           | Host join-build predicate declaration                                  |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | `raw_eligible`/`raw_columns` profile fields and JSON serialization     |
| `src/aigen_rel_lane.c`                                               | Typed inline host group kernel, host join build, raw eligibility facts |
| `src/aigen_rel_codegen.c`                                            | Skip generated build kernel for host-built join nodes                  |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | Raw eligibility facts, refined rule gate and rule disposition          |
| `tests/test_rel_kernel.c`                                            | Host group selection/aggregate fixture and host join-build fixture     |
| `docs/fullchain-optimization-framework.md`, `docs/terminal-state.md` | Host kernel policy, rule gate and closure matrix                       |
| `docs/native-fullchain.md`, `README.md`, `docs/string-search.md`     | Refreshed fair table, range and receipt paths                          |
