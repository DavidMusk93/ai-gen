---
id: "0228"
title: "W68: bounded bitset membership for dense anti/semi host join"
status: done
priority: P1
area: [lane, join, anti, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Replace per-probe hash math and chain lookup with a tiny L1-resident bitset when the two-column host anti/semi build side has a bounded i32 key span."
compat: "Build selection, key membership, anti/semi keep semantics and output order are exact; builds with wider spans, large build sides or allocation failure keep the existing hash probe path."
---

# W68: bounded bitset membership for dense anti/semi host join

## Summary

- q16 node5 anti join probes 8M partsupp rows against a small filtered
  supplier set; W63 direct emit still paid hash math and chain lookup per row.
- W68 detects bounded build key span (<=131072) and small build side
  (<=65536 rows), builds a bitset in L1/L2, and probes membership by one
  shift/test per row. Emit semantics unchanged.
- Measured on ssh v41 (128-core host, taskset -c 10, 11 alternating rounds):
  SF10 node5 27.70 -> 23.09 ms (-16.64%), total CPU 406.0 -> 399.5 ms
  (+1.60%); SF1 node5 2.90 -> 2.50 ms (-13.8%), total CPU 47.7 -> 47.4 ms
  (+0.63%).
- Final binary SHA-256:
  bc8149d4521f6026d02657f7ada1ce56f9509b37a99d14a9d31ab936cd1769a7.
- Changed executable C lines covered 5/5 (100%) by q16 fixture.

## Geometry

```text
+---------------------------+
| small bounded build keys  |
+---------------------------+
              |
              v
+---------------------------+
| dense L1 bitset members   |
+---------------------------+
              |
              v
+---------------------------+
| direct 2x4B emit on keep  |
+---------------------------+
```

## Evidence

| Check                  | Result                      |
| ---------------------- | --------------------------- |
| v41 SF10 q16 node5     | 27.70 -> 23.09 ms (-16.64%) |
| v41 SF10 q16 total CPU | 406.0 -> 399.5 ms (+1.60%)  |
| v41 SF1 q16 node5      | 2.90 -> 2.50 ms (-13.8%)    |
| v41 SF1 q16 total CPU  | 47.7 -> 47.4 ms (+0.63%)    |
| Changed-line coverage  | 5/5 (100.0%)                |

## Decision log

| Observation                           | Decision                      |
| ------------------------------------- | ----------------------------- |
| Tiny build side with bounded i32 span | Build dense bitset            |
| Wider span/large build side           | Keep existing hash chain path |
| Null bitset allocation                | Fall back to hash chain       |

## Verification gates

- Executed ssh v41 `make test` passed and `make test-filc` passed with
  filc-sdk; local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 5/5 (100%) via gcov.

## Boundaries and next

- Bitset path requires existing pair-shape gate, build_rows in 1..65536,
  span <=131072 and successful calloc; otherwise hash chain path runs.
- Next: q16 group8 cache layout or raw scan hotspots separately.
