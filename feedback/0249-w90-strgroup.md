---
id: "0249"
title: "W90: host string-boolean group expressions remove q12 JIT"
status: done
priority: P1
area: [group, host, jit, string, fairness, memory]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Support string OR-of-EQ and NOT aggregate expressions in host groups for single string-key groups, removing LLVM preparation and memory from q12; fair v41 wall q12 -2.27%, maxRSS -2.75%."
compat: "Keyed expression host groups only accept numeric single-key/single expression or string single-key with up to two string-boolean aggregates; all other keyed shapes and flow-bridge paths keep existing behavior; all 22 local SF1 and 12 v41 outputs match W88 byte for byte."
---

# W90: host string-boolean group expressions remove q12 JIT

## Summary

- W88 left q12 with JIT preparation (8.5 ms) because its group aggregates
  sum OR/NOT string equality predicates over a string group key.
- W90 compiles OR-of-string-EQ and NOT into a host expression, evaluates it
  against raw slices in the generic host group loop, and gates keyed
  expression host groups to preserve flow-bridge and complex-key fallbacks.
- Fair v41 default single-thread 7 alternating rounds: SF1 q12 wall 276.4 ->
  270.2 ms (-2.27%) and maxRSS 392.9 -> 382.1 MB (-2.75%); other 11 queries
  neutral; all 22 local SF1 and 12 v41 outputs byte-identical.
- Changed instrumented executable C lines: 65/73 (89.0%).

## Geometry

```text
+------------------------------+
| string key group             |
+------------------------------+
               |
               v
+------------------------------+
| OR/NOT string EQ host expr   |
+------------------------------+
               |
               v
+------------------------------+
| no JIT module for q12        |
+------------------------------+
```

## Decision log

| Observation                                            | Decision                                                      |
| ------------------------------------------------------ | ------------------------------------------------------------- |
| q12 group sums string OR/NOT predicates                | Compile OR-of-EQ + NOT into host gexpr                        |
| Flow bridge fixture also has string key + 2 aggs       | Restrict string-key extension to all-STR_OR_EQ aggs           |
| Other keyed expression shapes may be slow in host loop | Keep numeric single-key/single-agg and string bool gates only |

## Verification gates

- Local and v41 make test passed; v41 make test-lane passed.
- test_rel_kernel adds string group expression fixture compared against reference output.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-strgroup-2027-01-01/fair-ab.json.
