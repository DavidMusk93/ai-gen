---
id: "0179"
title: "Wave 18: unrolled raw hot loops and sparse semi/anti host probes"
status: done
priority: P0
area: [fullchain, raw-scan, host-kernels, join, cache, fair-duel]
created: 2026-12-27
updated: 2026-12-27
target_gain: "Unroll the non-filtered raw tile parse hot loop and extend sparse word-bitmap host join probes to semi/anti joins, including swapped streaming probes."
compat: "Exact oracle, join output rows and order, selection mapping and errors stay unchanged. The raw loop tuning keeps a portable fallback for Clang/Fil-C and leaves filtered and deferred-decode paths on their default schedule. Host join probe compilation accepts SEMI/ANTI with left-only copies and swapped flag marking; filter gating, policy facts, oracle and 44-receipt protocol are unchanged."
---

# Wave 18: unrolled raw hot loops and sparse semi/anti host probes

## Summary

- The Wave 17 profile left scan at 5931 ms, join 1182 ms, filter 643 ms and
  group 507 ms. Wave 18 targets raw tile parsing hot-loop throughput and sparse
  semi/anti joins still running generated swapped probes.
- The non-filtered raw tile parser runs with a GCC `O3` unroll attribute and
  128-byte entry alignment so the delimiter dispatch and numeric field stores
  fill the CPU pipeline better. Filtered scanning and deferred column decode
  keep the default `O2` schedule because unrolling them regressed q6 and did
  not help lazy decode; Clang and Fil-C use the portable fallback.
- Raw scan wins: q1 scan0 `435.1 -> 422.2 ms`
  (`-3.0%`), q3 scan2 `325.8 -> 318.7 ms`
  (`-2.2%`), q5 scan10 `298.2 -> 290.0 ms`
  (`-2.8%`), q8 scan11 `346.8 -> 336.9 ms`
  (`-2.9%`), q9 scan7 `441.6 -> 429.0 ms`
  (`-2.9%`), q10 scan2 `204.3 -> 191.2 ms`
  (`-6.4%`) and q20 scan4 `224.7 -> 211.0 ms`
  (`-6.1%`).
- Host join probe compilation now accepts SEMI and ANTI joins with left-only
  copy groups, and swapped streaming semi/anti probes run a host C kernel that
  marks build match flags with the existing sparse 64-bit word bitmap filter.
  q4 join4 drops `57.6 -> 39.6 ms` (`-31.2%`)
  and q4 executes `419.7 -> 393.6 ms` (`-6.22%`); the
  swapped semi/anti fixture asserts the host-probe profile flag.
- Paired SF2 profile A/B against Wave 17 on core 37: compile totals
  `328.2 -> 329.0 ms` (`+0.25%`),
  execution totals `8401.8 -> 8239.3 ms`
  (`-162.6 ms`, `-1.94%`); q1
  `621.4 -> 607.9 ms` (`-2.17%`), q5
  `512.8 -> 495.3 ms` (`-3.42%`), q8
  `483.5 -> 471.4 ms` (`-2.51%`), q9
  `791.4 -> 777.3 ms` (`-1.78%`) and q20
  `326.2 -> 311.3 ms` (`-4.57%`).
- Rejected/iterated during Wave 18: a two-phase raw ends-buffer parser
  regressed q1 all-column (`+17%`), DEC2 (`+13%`) and date (`+10%`) with lower
  IPC; a slice-scan plus column-decode parser regressed q1 all-column
  (`+17%`), DEC2 (`+13%`) and q6 (`+21%`) from extra cache traffic; applying
  the unroll attribute to the filtered path regressed q6 (`+5-8 ms`); and
  unrolling deferred decode helpers regressed q6 (`+4 ms`). All were measured
  and not kept.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.099952-0.374695` of DuckDB time (`2.67x-10.00x
  faster`); all `<= 0.50`. Previous range was `0.102-0.355`.
- Worst is `q16 SF1` at `0.374695` (was
  `0.354587`); fastest `q14 SF2` at `0.099952`;
  q1 SF1/SF2 `0.158484` / `0.158204`; q4 SF1/SF2
  `0.170197` / `0.172864`; q6 SF1/SF2 `0.157728` / `0.155907`;
  q9 SF1/SF2 `0.196818` / `0.199811`; q20 SF1/SF2
  `0.141679` / `0.132404`.
- SF2 profile suite 22 cases, 0 failures; profile compile totals
  `332.4 -> 328.7 ms`; execute range
  `43-774 ms`; scan `5931.3 ->
  5776.1 ms`, join `1182.3 -> 1177.0 ms`,
  filter `643.0 -> 634.7 ms`, group
  `507.4 -> 514.9 ms`.
- Receipts and profile bind source digest `0344fbdbec6b2395b4e238683399537b971e2d93e86acfe4e12600e9b451c902` and binary SHA-256
  `494268dcf4e9d99fd422edf1165b85fa26bc6d75fc80e8eac6939c2adea450d9`.
- Terminal plan: 28 candidate hypotheses, 7 matched candidate rules,
  `19` matched regimes including `join_host_probe_routed`,
  `closure.terminal=true`, `closure.registry_complete=true`,
  `closure.open_rules=[]`, `next_action=hold_or_extend_measurement`.

## Verification gates

- Local `make test`, `make test-filc`, `make verify`, framework 21 tests.
- Remote `test_raw`, `test_rel_kernel`, `test_rel`, profile runner.
- Unit fixtures cover the 262144-probe sparse host join bitmap filter and the
  swapped semi/anti host probe profile flag; existing exact oracles cover all
  affected queries including q4 semi join.
- `code-lint` 0 findings on changed code files; `md-lint`,
  `check-public-tree.py`, `git diff --check`; CI gates passed on the PR.

## Files

| Component                             | Role                                                                  |
| ------------------------------------- | --------------------------------------------------------------------- |
| `src/aigen_raw.c`                     | GCC O3 unroll on non-filtered tile parse, 128-byte entry alignment    |
| `src/aigen_rel_lane.c`                | Host SEMI/ANTI join probe compile, left-only copies and swapped flags |
| `tests/test_rel_kernel.c`             | Swapped semi/anti fixture asserts the host join probe profile flag    |
| `docs/terminal-state.md`, `README.md` | Closure, digest, table and prose updates                              |
