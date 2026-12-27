---
id: "0178"
title: "Wave 17: compact word-bitmap prefilter for sparse host join probes"
status: done
priority: P0
area: [fullchain, host-kernels, join, cache, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Reject unmatched rows of sparse host join probes with one compact 64-bit word load instead of random hash-bucket loads and unpredictable bucket branches."
compat: "Exact oracle, join output order, selection mapping and errors stay unchanged; the filter sets two bits per build key in one mixed-hash word and rejects only when either probe bit is clear, so build keys never false-negative. It is gated to host-probe-capable inner joins with at least 128 build rows, at least 262144 probe rows and build rows at most one eighth of probe rows; policy facts, oracle and 44-receipt protocol are unchanged."
---

# Wave 17: compact word-bitmap prefilter for sparse host join probes

## Summary

- The Wave 16 profile left scan at 5898 ms, join 1328 ms, filter 648 ms and
  group 520 ms. Wave 17 keeps raw parsing and other kernels fixed and targets
  sparse host join probes: random bucket loads and unpredictable bucket
  branches dominate q17, q8, q9, q10 and q11 joins.
- The host join probe now builds an optional compact 64-bit word bitmap for
  build keys. Each build key sets two bits inside one word selected by
  `hash * 0x9e3779b97f4a7c15`; a probe tests a single word and rejects without
  touching `hash_slots` when either bit is clear. Rejection can only happen
  on missing keys, so build matches never false-negative and output order and
  selection copies are unchanged.
- Filter admission is generic: host-probe-capable single fixed-width inner
  joins with at least 128 build rows, at least 262144 probe rows and build rows
  at most one eighth of probe rows. The word count is a power of two from half
  the build rows, at least 64 words and capped at `2^17` words (1 MiB), so the
  bitmap stays smaller than the bucket array and cache-friendly.
- q17 join5 drops `86.1 -> 32.7 ms` (`-62.1%`),
  q8 join12 `84.3 -> 37.5 ms` (`-55.5%`),
  q9 join8 `111.5 -> 77.5 ms` (`-30.5%`),
  q10 join6 `35.4 -> 27.6 ms` (`-22.0%`)
  and q11 join5 `12.9 -> 6.4 ms` (`-50.1%`).
  q17 execute falls `409.2 -> 360.6 ms` (`-11.88%`)
  and q8 `535.9 -> 490.2 ms` (`-8.53%`).
- Paired SF2 profile A/B against Wave 16 on core 37: compile totals
  `330.0 -> 330.4 ms` (`+0.12%`),
  execution totals `8582.5 -> 8435.9 ms`
  (`-146.6 ms`, `-1.71%`); q9
  `808.5 -> 795.7 ms` (`-1.58%`) and q10
  `439.7 -> 431.3 ms` (`-1.92%`).
- Rejected/iterated during Wave 17: a two-load global bitmap bloom with a
  second multiply regressed large-build q5 (`+8.9 ms`) and tiny-build q18
  (`+3.3 ms`); capping the word bitmap at 512 KiB regressed q5/q3; a
  single-byte tag per bucket would false-negative colliding keys; a noinline
  match-copy helper regressed q5/q9 by `7-11 ms`; and a two-phase raw tile
  parser cut instructions but lowered IPC enough to regress q1 all-column
  parsing (`+21%`). All were measured and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.102456-0.354587` of DuckDB time (`2.82x-9.76x
  faster`); all `<= 0.50`. Previous range was `0.102-0.351`.
- Worst is `q16 SF1` at `0.354587` (was
  `0.350683`); fastest `q14 SF2` at `0.102456`;
  q1 SF1/SF2 `0.161759` / `0.161651`; q7 SF1/SF2
  `0.244984` / `0.250149`; q8 SF1/SF2 `0.166054` / `0.160133`;
  q9 SF1/SF2 `0.195519` / `0.200237`; q10 SF1/SF2
  `0.170148` / `0.164956`; q17 SF1/SF2
  `0.189182` / `0.187428`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `342.8 -> 332.4 ms`; execute range
  `43-832 ms`; scan `5897.7 ->
  5931.3 ms`, join `1327.9 -> 1182.3 ms`,
  filter `647.7 -> 643.0 ms`, group
  `520.0 -> 507.4 ms`.
- Receipts and profile bind source digest `81cf53172e763b3899fbc186e447bb717ae82ab90c03d2ed4451ec9d84c3987b` and binary SHA-256
  `bb492b0e0d2eb089d8979e0f5fa24b85463b424274baecd30a205dbffa665140`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `join_host_probe_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- New 262144-probe, 128-build kernel fixture exercises the filtered host join
  probe path (including sparse true matches and a non-matching probe
  population) against the reference runner and asserts the host-probe
  profile facts; existing exact oracles cover all affected queries.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                             | Role                                                                 |
| ------------------------------------- | -------------------------------------------------------------------- |
| `include/aigen_rel_codegen.h`         | Append word-bitmap pointer and word mask fields to the shared IO ABI |
| `src/aigen_rel_lane.c`                | Build the compact word bitmap and test it in host join probe loops   |
| `tests/test_rel_kernel.c`             | 262144-row sparse join fixture covering the filtered host probe path |
| `docs/terminal-state.md`, `README.md` | Closure, digest, table and prose updates                             |
