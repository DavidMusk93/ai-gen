---
id: "0021"
title: "Join kernel gates: 0.24 s, and a hang is a failure instead of a timeout"
status: done
priority: P0
area: [testing, join]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Catch kernel-level defects in a second instead of discovering them by timing out a measurement"
compat: "Adds tests/test_join_kernel.c to test-lane; bounded probes in both the kernel and the reference."
---

## Summary

Three defects in a row were found by running a measurement and waiting for
it: a missing basic-block terminator, a null bloom pointer read inside JIT
code, and a probe loop with no empty slot to find.

Each cost a timeout or an unreadable crash. The join now has a gate that
runs in **0.24 seconds** and turns the last class into a failing assertion.

| Case                                | What it proves                                                                |
| ----------------------------------- | ----------------------------------------------------------------------------- |
| `partitions=1,2,4` at capacity 4096 | the kernel, its slices and the merge agree with the reference on 1,500 groups |
| capacity 1024 with 1,500 groups     | the probe is bounded: the run returns with a mismatch instead of spinning     |
| 8 partitions at capacity 4096       | a per-slice table below the validator's floor is refused before codegen       |

Every case runs under `SIGALRM`: a kernel that does not return prints
`FAIL timeout: kernel did not return` and exits non-zero. The suite is part of
`make test-lane` and therefore of CI.

## The bug that made this necessary

`aigen_join_codegen` probed until it found an empty slot.

With a table smaller than the key set there is no empty slot, so the loop
never ends, and the same is true of the C reference -- which runs *first*,
which is why the timeout looked like a harness problem.

Both now bound the walk (`steps > mask` means "treat as full"), which
converts a mis-sized experiment into a visible wrong answer.

The gate also proved an earlier assumption wrong: with 1,500 groups and 4
partitions, capacity 4096 is *not* undersized, because each slice only sees
about 375 groups.

The validator's per-slice floor of 1024 makes a hung partitioned run
unreachable through that path, and the gate now asserts exactly that.

## Decision log

| Date       | Decision                                                                                                                                                  |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Kernel-level gates come before measurements. A measurement that hangs teaches nothing; a gate that hangs in 30 s teaches the same thing in 30 s.          |
| 2026-12-17 | The gate runs partitions serially: it is a correctness test for the partitioning, and a thread schedule would add nondeterminism without adding coverage. |
| 2026-12-17 | Both the kernel and the reference bound their probe. Fixing only the kernel would have left the oracle able to hang the suite.                            |
| 2026-12-17 | Undersized-table cases assert *mismatch*, not *success*: the right behaviour is a bounded wrong answer that the exactness gate rejects.                   |
