---
id: "0242"
title: "W82: dedicated eager raw range scanners for common column layouts"
status: done
priority: P1
area: [raw, eager, pipeline, cache, fairness]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Dispatch eager raw range parsing of exact layouts [I32,I32] and [SKIP,I32,STR] to dedicated inline parsers instead of generic per-field dispatch; fair default single-thread q13 wall -1.21%, SF10 q16 wall -2.52%, total CPU and maxRSS neutral."
compat: "Only exact all-active two-I32 and skip-plus-I32-plus-STR layouts take new range parsers; serial, opt-in chunked parallel, error line/column, CRLF, EOF and generic fallback semantics stay intact."
---

# W82: dedicated eager raw range scanners for common column layouts

## Summary

- After W81 tile layouts, eager raw scans remain major costs: q16 partsupp
  [I32,I32] ~96ms and q13 orders [SKIP,I32,STR] ~38ms.
- W82 adds raw_eager_layout_kind and two dedicated range scanners used by
  both serial and opt-in chunked parallel paths, keeping row_base target and
  line base adjustments exact.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU): SF1 q13 wall 98.9 -> 97.7 ms (-1.21%);
  SF10 q16 wall 401.6 -> 391.5 ms (-2.52%); total process CPU tracks wall;
  maxRSS neutral. Execution paired CPU q13 -1.63%, q16 -2.44%.
- SF1/SF10 outputs match W80 byte for byte. Changed instrumented executable
  C lines: 13/13 (100.0%).

## Geometry

```text
+------------------------------+
| eager raw range parse        |
+------------------------------+
               |
               v
+------------------------------+
| dedicated inline parse       |
+------------------------------+
```

## Evidence

| Check                 | Result                            |
| --------------------- | --------------------------------- |
| SF1 q13 wall          | 98.9 -> 97.7 ms (-1.21%)          |
| SF10 q16 wall         | 401.6 -> 391.5 ms (-2.52%)        |
| Total process CPU     | 98.9->97.7 / 401.4->391.4 ms      |
| maxRSS q13/q16        | 192.5->192.0 / 460.1->463.1 MB    |
| Exact outputs         | q13 and q16 byte-identical vs W80 |
| Changed-line coverage | 13/13 (100.0%)                    |

## Decision log

| Observation                            | Decision                          |
| -------------------------------------- | --------------------------------- |
| Eager partsupp/orders dominate q16/q13 | Dedicated range layouts           |
| Parallel workers reuse range parser    | Gate inside shared range function |
| Skip field must not add parse branches | Dedicated skip/i32/str loop       |
| Error row bases must remain global     | Reuse row_base and line_base      |

## Verification gates

- Local and v41 make test / make test-filc passed.
- Added eager2/eager3 fixtures covering values, CRLF, no-newline EOF,
  column line errors and skip mapping.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-eagerlayout-2026-12-31/fair-ab.json.

## Boundaries and next

- Only exact layouts dispatch; all other schemas and lazy/compact tile paths
  remain on existing generic code.
- Next: evaluate other high-volume eager/tile layouts and bounded memory
  footprint improvements under fair default single-thread.
