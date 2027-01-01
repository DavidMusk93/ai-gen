---
id: "0250"
title: "W91: host LIKE aggregate group removes q14 JIT"
status: done
priority: P1
area: [group, host, jit, string, fairness, memory]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Compile LIKE(col,pattern) multiplied by a numeric host expression for keyless host groups, removing q14 LLVM preparation and memory; fair v41 wall q14 -4.44%, maxRSS -4.0%."
compat: "Only keyless group aggregates whose expression tree is LIKE times a compilable numeric expression use the host path; all other keyed or expression shapes keep JIT; 22 local SF1 and 12 v41 outputs match W90 byte for byte."
---

# W91: host LIKE aggregate group removes q14 JIT

## Summary

- q14 remained JIT because its keyless group aggregates `SUM(LIKE(c2,"%PROMO%") * (c0 * (100 - c1)))`.
- W91 adds a host group expression kind for LIKE multiplied by a numeric expression, reusing the existing numeric evaluator and compiled LIKE program.
- Fair v41 default single-thread 7 alternating rounds: q14 wall 139.7 -> 133.5 ms (-4.44%) and maxRSS 264.5 -> 254.0 MB (-4.0%); other 11 queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 57/60 (95.0%). All verification ran on v41 because the local environment is unstable.

## Geometry

```text
+------------------------------+
| keyless group expression     |
+------------------------------+
               |
               v
+------------------------------+
| LIKE * DIFF_MUL host gexpr   |
+------------------------------+
               |
               v
+------------------------------+
| no JIT module for q14        |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF1 q14 wall          | 139.7 -> 133.5 ms (-4.44%)             |
| SF1 q14 maxRSS        | 264.5 -> 254.0 MB (-4.0%)              |
| Other 11 queries      | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 57/60 (95.0%)                          |

## Decision log

| Observation                                                  | Decision                                                       |
| ------------------------------------------------------------ | -------------------------------------------------------------- |
| q14 group is keyless and LIKE multiplied by DIFF_MUL         | Add host LIKE_MUL gexpr kind                                   |
| LIKE pattern compiled once per group                         | Store compiled like_program in gexpr                           |
| Keyed single numeric fast path cannot evaluate string slices | Reject LIKE_MUL from single-key fast path, use host group loop |

## Verification gates

- Verification ran only on v41 per environment constraint; v41 make test and make test-lane passed.
- test_rel_kernel adds LIKE group reference/profile fixture.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-likegroup-2027-01-01/fair-ab.json.

## Boundaries and next

- LIKE_MUL is admitted only for keyless host groups and compilable numeric inner expressions; keyed LIKE expressions and other complex functions remain JIT.
- Next: speed up remaining q19 string filters and q20 multi-key join build without regressing host loop locality.
