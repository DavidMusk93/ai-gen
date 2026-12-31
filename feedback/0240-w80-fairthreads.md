---
id: "0240"
title: "W80: explicit opt-in raw threads and aligned fairness receipts"
status: done
priority: P0
area: [fairness, raw, parallel, measurement, receipt]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Make multi-threaded eager raw parsing opt-in via AIGEN_RAW_THREADS (default 1, serial single-thread) so the default engine remains thread-aligned with DuckDB threads=1; add fair wall, total process CPU and maxRSS receipts for 1-core and 8-core budgets."
compat: "Default remains byte-identical single-thread parser; AIGEN_RAW_THREADS=2..8 enables bounded parallel eager scans on Linux/GCC; filc/clang and small files stay serial."
---

# W80: explicit opt-in raw threads and aligned fairness receipts

## Summary

- W79's unconditional parallel eager scan broke thread-parity with the
  DuckDB threads=1 baseline, and its receipt used CLOCK_THREAD_CPUTIME_ID
  main-thread CPU while taskset pinned the process to one core. The claimed
  q13/q16 CPU improvement was a measurement artifact; W79 is superseded by
  W80.
- W80 makes parallel eager raw parsing opt-in via AIGEN_RAW_THREADS
  (default 1; values 2..8; capped by online CPUs). Default is the previous
  serial single-thread path.
- Fair v41 measurements (median of 7 alternating rounds, wall and total
  process CPU via wait4 rusage, maxRSS):
  - default 1-core vs W78 single-thread: q13 98.8 -> 99.3 ms wall
    (+0.5%, neutral); q16 400.3 -> 401.1 ms (+0.2%, neutral).
  - opt-in AIGEN_RAW_THREADS=8 on taskset -c 10-17 vs W78 8-core budget:
    q13 wall 99.4 -> 92.7 ms (-6.7%), total CPU 99.3 -> 119.6 ms (+20.4%);
    q16 wall 403.7 -> 354.5 ms (-12.2%), total CPU 403.7 -> 428.0 ms
    (+6.0%); maxRSS neutral.
- Aligned DuckDB v1.5.2 on same v41 host and files:
  - threads=1, taskset -c 10: q13 wall 496.1 ms / CPU 635.8 ms / RSS 104.5 MB;
    q16 wall 1453.5 ms / CPU 1570.3 ms / RSS 236.9 MB.
  - threads=8, taskset -c 10-17: q13 wall 169.8 ms / CPU 704.5 ms / RSS 160.8 MB;
    q16 wall 393.8 ms / CPU 1910.5 ms / RSS 335.7 MB.
- Fair conclusion: default ai-gen remains single-thread and faster than DuckDB
  threads=1 (q13 5.0x wall, q16 3.6x wall); opt-in 8-thread ai-gen is faster
  in wall than DuckDB threads=8 (q13 1.83x, q16 1.11x wall) and uses much less
  total CPU, while explicitly trading higher total CPU than its own
  single-thread mode for lower wall. W79's old CPU receipt is marked
  corrected and must not be cited.

## Geometry

```text
+-------------------------------+
| eager raw file >= 1 MiB       |
+-------------------------------+
                |
                v
+-------------------------------+
| AIGEN_RAW_THREADS unset or 1  |
+-------------------------------+
                |
                v
+-------------------------------+
| serial single-thread parser   |
+-------------------------------+
```

```text
+-------------------------------+
| AIGEN_RAW_THREADS=2..8        |
+-------------------------------+
                |
                v
+-------------------------------+
| newline split + SSE2 row count|
+-------------------------------+
                |
                v
+-------------------------------+
| bounded pthread chunk parse   |
+-------------------------------+
```

## Evidence

| Check                              | Result                                              |
| ---------------------------------- | --------------------------------------------------- |
| default 1-core q13 wall            | 98.8 -> 99.3 ms (+0.5% neutral)                     |
| default 1-core q16 wall            | 400.3 -> 401.1 ms (+0.2% neutral)                   |
| opt-in 8-core q13 wall / total CPU | 99.4 -> 92.7 ms (-6.7%) / 99.3 -> 119.6 (+20.4%)    |
| opt-in 8-core q16 wall / total CPU | 403.7 -> 354.5 ms (-12.2%) / 403.7 -> 428.0 (+6.0%) |
| DuckDB threads=1 q13/q16 wall      | 496.1 / 1453.5 ms; maxRSS 104.5 / 236.9 MB          |
| DuckDB threads=8 q13/q16 wall      | 169.8 / 393.8 ms; maxRSS 160.8 / 335.7 MB           |
| Opt-in switch                      | AIGEN_RAW_THREADS=2..8; default 1 serial            |

## Decision log

| Observation                                    | Decision                                    |
| ---------------------------------------------- | ------------------------------------------- |
| W79 changed thread parity silently             | Default 1 thread; opt-in env only           |
| Main-thread CPU under single-core taskset lied | Receipts use wall + total wait4 process CPU |
| DuckDB baseline was threads=1                  | Add paired threads=1 and threads=8 receipts |
| Multi-core latency costs more total CPU        | Report wall and total CPU side by side      |

## Verification gates

- Added test_raw fixture sets AIGEN_RAW_THREADS=4 and unsets it afterwards;
  default raw tests stay serial.
- Local and v41 make test and make test-filc passed; exact SF1/SF10 outputs
  matched.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed-line coverage recorded in docs/receipts/sf1-fairthreads-2026-12-31/.

## Boundaries and next

- Opt-in parallel is Linux/GCC only; clang/filc and files below 1 MiB use the
  serial range parser; AIGEN_RAW_THREADS invalid or 1 stays serial.
- Future performance claims must declare core range, thread budget, wall,
  total CPU and RSS; single-thread claims use default mode only.
