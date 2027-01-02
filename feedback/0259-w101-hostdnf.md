---
id: "0259"
title: "W101: host DNF string filters remove filter JIT preparation"
status: done
priority: P1
area: [filter, host, jit, memory, fairness]
created: 2027-01-02
updated: 2027-01-02
target_gain: "Compile string-only conjunctions and disjunction-of-conjunctions filters on the host, removing LLVM filter preparation and using packed masked-word string comparisons; v41-only fair wall q19 -5.12%, q7 -1.82%, q16 -1.17%."
compat: "Only filter shapes that previously failed host compilation use the new string DNF paths; existing specialized filter kinds keep priority, literals over 24 bytes keep prior scalar fallback, raw mapping zero-page reads are bounded to 24 bytes, and v41 12/12 outputs are byte-identical."
---

# W101: host DNF string filters remove filter JIT preparation

## Summary

- W100 profiles still paid LLVM engine preparation on q7, q16 and q19 because a filter node was rejected by host compilation, even though the surrounding joins and groups were host-executed.
- W101 adds a bounded host DNF compiler (up to four branches) over string equality/negation lists, numeric comparisons and bitmask IN lists, and prefix LIKE terms; it also allows string-only host conjunctions with a sequential term fast path.
- String terms compare raw slices with packed 8/16/24-byte masked word reads inside the raw mapping zero-page contract, and DNF branches short-circuit before later terms.
- v41-only fair default single-thread 7 alternating rounds: q19 wall 212.95->202.04 ms (-5.12%), maxRSS 366.3->352.3 MB (-3.82%); q7 271.81->266.87 ms (-1.82%); q16 344.22->340.18 ms (-1.17%), maxRSS 462.9->454.9 MB (-1.72%); other nine queries neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable C lines: 396/428 (92.5%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| host filter compile fallback |
+------------------------------+
               |
               v
+------------------------------+
| DNF branches + packed slices |
+------------------------------+
               |
               v
+------------------------------+
| no filter LLVM preparation   |
+------------------------------+
```

## Evidence

| Check                   | Result                                                   |
| ----------------------- | -------------------------------------------------------- |
| SF1 q19 wall            | 212.95 -> 202.04 ms (-5.12%)                             |
| SF1 q19 maxRSS          | 366.3 -> 352.3 MB (-3.82%)                               |
| SF1 q7 wall             | 271.81 -> 266.87 ms (-1.82%)                             |
| SF10 q16 wall           | 344.22 -> 340.18 ms (-1.17%)                             |
| SF10 q16 maxRSS         | 462.9 -> 454.9 MB (-1.72%)                               |
| Filter JIT compile time | q19 18.2 -> 0.5 ms, q16 7.5 -> 0.4 ms, q7 16.8 -> 9.3 ms |
| Other queries           | neutral within noise; q12/q13 rechecked at 11 rounds     |
| Exact outputs           | v41 12/12 byte-identical vs W100                         |
| Changed-line coverage   | 396/428 (92.5%)                                          |

## Decision log

| Observation                                | Decision                                          |
| ------------------------------------------ | ------------------------------------------------- |
| Filter shapes rejected by host forced JIT  | Add host DNF fallback before declaring JIT needed |
| String comparisons dominated filter loop   | Pack literals into masked 8-byte word comparisons |
| Numeric IN lists recur in TPC-H predicates | Compress small-span lists into one bitmask test   |
| q7 group date-year key still needs LLVM    | Keep residual group JIT for a later wave          |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- Existing q16 fixture, new q19 fixture and DNF fixture cover branch combinations, LIKE/prefix, numeric IN bitmasks, fallback lists and negative terms.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-hostdnf-2027-01-02/fair-ab.json.

## Boundaries and next

- Existing specialized host filter kinds keep priority; DNF handles up to four branches and string literals up to 24 bytes, otherwise compilation declines to the existing fallback.
- Prefix LIKE fast path only applies to a single anchored-start segment; multi-segment and fallback pattern semantics keep the existing program evaluator.
- Next: host group support for date-year expression keys (q7 residual JIT) and flow-bridge q1 group preparation.
