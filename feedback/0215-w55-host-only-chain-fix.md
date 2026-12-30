---
id: "0215"
title: "W55: fall back scan-join chains when the terminal join is host-only"
status: done
priority: P0
area: [core, lane, join, chain, crash]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Fix the SF100 q16 core dump by making scan-filter-join chains fall back before admission when their terminal join is a host-only dense-domain join whose probe kernel was intentionally not compiled."
compat: "The fallback still produces exact reference answers; q16 SF1/SF2 CPU minima stay within measurement noise and SF10/SF1/SF2 exact oracles pass, while SF100 q16 completes instead of segfaulting."
---

# W55: fall back scan-join chains when the terminal join is host-only

## Summary

- SF100 q16 segfaulted in lane_chain_join_apply: scan0-filter1-join6
  formed a fused chain, but join6 is host-only because its build side is the
  anti join5, and lane preparation intentionally skipped its probe/built
  kernels. Chain preparation then built a generic hash table and called a
  null probe pointer.
- W55 makes lane_chain_execute return 0 before opening a reader when the
  chain terminal is a host-only join. The normal chain fallback materializes
  the filtered scan, then lane_join runs the supported dense-domain host-only
  direct join path.
- SF100 q16 now completes with answer_rows 27840 and execute_cpu 12.75 s
  instead of dumping core; SF10 q16 exact oracle remains 27840 rows; q16
  SF1/SF2 CPU minima stay within about one percent.
- Final binary SHA-256:
  966132aa2c8332f5c7a75aa23947d0ab2a02341960739bfec5db51011c453747.
- Changed-line coverage is 3/3 executable changed C lines (100%) measured
  with gcov over test_rel_kernel; added q16_chain_host_only_fixture executes
  the true fallback branch with 2100 matching part rows.

## Geometry

```text
SF100 q16 chain admission
  scan0 -> filter1 -> join6 (build side = anti join5, host-only)
  old: chain builds generic hash of 80M build rows then calls NULL probe
  new: chain returns fallback before admission -> normal host-only direct join
```

## Evidence

| Check                   | Result                                                                               |
| ----------------------- | ------------------------------------------------------------------------------------ |
| SF100 q16 before        | SIGSEGV at lane_chain_join_apply line 4861, join_probe NULL, hash capacity 134217728 |
| SF100 q16 after         | answer_rows 27840, execute_cpu 12.75 s, wall 37.14 s, maxrss 4.6 GB                  |
| SF10 q16 exact          | answer_rows 27840, oracle_verified true, execute 869.7 ms                            |
| q16 SF1 CPU min         | 61.1 -> 61.9 ms (within noise)                                                       |
| q16 SF2 CPU min         | 120.3 -> 121.1 ms (within noise)                                                     |
| Changed C line coverage | 3/3 (100.0%) over test_rel_kernel                                                    |

- Crash reproduction stack: SIGSEGV at PC 0 through
  lane_chain_join_apply -> lane_chain_execute on q16 SF100 raw mirror.
- The added q16 fixture drives 2100 filter-passing part rows so scan-operator
  fusion is admitted, then checks lane output against the reference.

## Decision log

| Observation                                                    | Decision                                                 |
| -------------------------------------------------------------- | -------------------------------------------------------- |
| Host-only join skips compiled probe/built kernels by design    | Do not use fused scan-join chain for that terminal       |
| Chain fallback already executes scan-filter then normal join   | Return 0 before reader allocation and reuse fallback     |
| q16 SF100 has 80M build rows and admitted dense chain at scale | Fix at chain admission boundary, not query-specific data |
| SF1/SF2 previously fell back through policy admission anyway   | Preserve path and exact outputs; guard is one check      |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Plan-shape audit across q1..q22: only q16 has a host-only join shape;
  q16 SF1/SF2/SF10 exact oracle verified with final binary, while the
  remaining 21 queries take unchanged join paths (W54 44/44 exact baseline).
- SF10 q16 exact oracle; SF100 q16 completion and answer_rows 27840.
- Changed C line coverage 3/3 (100.0%) measured with gcov.

## Boundaries and next

- The fallback materializes the filtered left input before the host-only
  direct join; this is correct and bounded by the filtered row count.
- Larger host-only joins may still benefit from a dedicated streamed host
  direct path in a later wave, but the core crash is closed with this guard.