---
id: "0237"
title: "W77: unroll-loops default tier for lane loop throughput"
status: done
priority: P1
area: [build, compiler, lane, pipeline]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Add -funroll-loops to the default CFLAGS tier so lane group, join and filter loops are unrolled by default instead of only the raw functions carrying RAW_HOT_OPT."
compat: "Only one Makefile CFLAGS flag changes; filc test commands keep explicit -O2. C semantics, query outputs, ordering and error messages are unchanged."
---

# W77: unroll-loops default tier for lane loop throughput

## Summary

- W76 enabled -O3 globally, but GCC O3 does not imply -funroll-loops;
  raw functions had explicit optimize("O3","unroll-loops") attributes while
  lane host loops remained dependent on O3 defaults.
- W77 adds -funroll-loops to the default CFLAGS tier so hot lane kernels
  (sorted merge joins, group loops, runtime filters and bridges) receive
  loop unrolling together with O3. filc test commands stay explicit -O2.
- v41 clean host (128 cores, taskset -c 10, 11 alternating rounds):
  q1 -0.25%, q6 +0.22% neutral, q13 +0.19% neutral, q19 -0.42%, q21
  -1.72%, q22 -0.42%; SF10 q16 -0.15% neutral.
- Final local normal binary SHA-256:
  2b63724fc9d4d0aedef0d92d53d30df22fe1c45242ca29c361d005df9fc830db.
- Changed executable C lines: 0/0 (100.0%); Makefile flag change only,
  existing fixtures cover the affected lane and raw paths.

## Geometry

```text
+-------------------------------+
| -O3 default tier              |
| raw attrs had unroll-loops    |
+-------------------------------+
                |
                v
+-------------------------------+
| -O3 -funroll-loops default    |
+-------------------------------+
                |
                v
+-------------------------------+
| lane join/group/filter loops  |
| unrolled + pipeline overlap   |
+-------------------------------+
```

## Evidence

| Check                  | Result                               |
| ---------------------- | ------------------------------------ |
| v41 SF1 q1 total CPU   | 270.42 -> 269.74 ms (-0.25%)         |
| v41 SF1 q6 total CPU   | 146.90 -> 147.23 ms (+0.22% neutral) |
| v41 SF1 q13 total CPU  | 78.44 -> 78.59 ms (+0.19% neutral)   |
| v41 SF1 q19 total CPU  | 205.06 -> 204.20 ms (-0.42%)         |
| v41 SF1 q21 total CPU  | 275.92 -> 271.19 ms (-1.72%)         |
| v41 SF1 q22 total CPU  | 44.50 -> 44.32 ms (-0.42%)           |
| v41 SF10 q16 total CPU | 369.50 -> 368.94 ms (-0.15% neutral) |
| Changed-line coverage  | 0/0 (100.0%)                         |

## Decision log

| Observation                           | Decision                            |
| ------------------------------------- | ----------------------------------- |
| O3 default fixed pipeline tier        | Build on it rather than local attrs |
| Lane loops not unrolled by O3 default | Add -funroll-loops globally         |
| q21 merge join/group loops dominate   | Verify q21 and broad six-query set  |
| filc test-filc commands pin -O2       | Keep explicit FILCC tier unchanged  |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 0/0 (100.0%); raw/lane/reference fixtures passed.
- All six SF1 raw query outputs matched baseline exactly; LTO experiment
  rejected as neutral.

## Boundaries and next

- Applies to default CFLAGS only; filc remains explicit O2 and all semantics
  are unchanged. q6/q13/q16 remain within measurement noise.
- Next: structural lane/raw kernel work with node-level profiling under the
  O3+unroll tier.
