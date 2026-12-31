---
id: "0241"
title: "W81: dedicated all-active raw tile scanners for common numeric/date layouts"
status: done
priority: P1
area: [raw, tile, pipeline, cache, fairness]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Dispatch all-active raw tiles with exact type layouts to dedicated inline parsers instead of generic per-field type dispatch and target array loads; default single-thread q1 wall -7.1%, q21 wall -2.6% with identical total CPU/RSS."
compat: "Only exact all-active layouts [DATE,STR,STR,DEC2,DEC2,DEC2,DEC2] and [I32,I32,DATE,DATE] without lazy/compact row offsets take the new paths; all other schemas, errors, CRLF, EOF and mappings stay on the generic parser."
---

# W81: dedicated all-active raw tile scanners for common numeric/date layouts

## Summary

- Profile shows unfused tile raw scans dominate q1 (219/256 ms) and q21
  (159/258 ms). Generic tile dispatch calls raw_store_field per delimiter
  with runtime type chain and target array loads.
- W81 adds two dedicated all-active layout scanners matching exact field type
  sequences, plus a small noinline layout selector covered by gcov.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and total wait4 CPU): SF1 q1 wall 293.7 -> 272.2 ms (-7.32%),
  q21 296.9 -> 290.8 ms (-2.06%); total process CPU equals wall within
  noise, maxRSS unchanged (290.5/290.5 MB q1; 395.0/396.3 MB q21).
- Execution-only paired CPU (no-oracle): q1 271.4 -> 251.1 ms (-7.50%);
  q21 272.3 -> 265.4 ms (-2.53%).
- All six SF1 outputs match W80 byte for byte. Changed instrumented
  executable C lines: 22/22 (100.0%).

## Geometry

```text
+------------------------------+
| raw tile next                |
+------------------------------+
               |
               v
+------------------------------+
| exact all-active layout gate |
+------------------------------+
               |
               v
+------------------------------+
| dedicated inline field parse |
+------------------------------+
```

## Evidence

| Check                        | Result                                |
| ---------------------------- | ------------------------------------- |
| SF1 q1 wall                  | 293.7 -> 272.2 ms (-7.32%)            |
| SF1 q21 wall                 | 296.9 -> 290.8 ms (-2.06%)            |
| SF1 q1/q21 total process CPU | 293.7->272.2 / 296.9->290.7 ms        |
| maxRSS q1/q21                | unchanged within noise                |
| Exact outputs                | six SF1 queries byte-identical vs W80 |
| Changed-line coverage        | 22/22 (100.0%)                        |

## Decision log

| Observation                              | Decision                        |
| ---------------------------------------- | ------------------------------- |
| q1/q21 raw tile dominates total CPU      | Dedicated layout scanners       |
| Type sequence is exact and all-active    | Gate on exact field_count/types |
| Lazy/compact needs row offsets contract  | Decline when compact or offsets |
| Error/CRLF/EOF semantics must stay exact | Share parsers and tests         |

## Verification gates

- Local and v41 make test / make test-filc passed.
- Added differential fixtures comparing dedicated tile output against eager
  generic tables for both layouts, CRLF, no-newline EOF and parse errors.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-layout-2026-12-31/fair-ab.json.

## Boundaries and next

- Only exact all-active layouts take new paths; generic fallback remains for
  lazy/compact, mappings with skips and other type orders.
- Next: extend layout dispatch to other high-volume numeric/date/string
  schemas and evaluate eager scanner specialization under fair single-thread.
