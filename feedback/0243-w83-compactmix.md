---
id: "0243"
title: "W83: dedicated compact-lazy raw tile scanners for mixed layouts"
status: done
priority: P1
area: [raw, tile, lazy, compact, pipeline, fairness]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Add dedicated compact-lazy tile scanners for exact [SKIP,STR,STR,I32] and [SKIP,DATE] layouts, preserving row_offsets lazy decode contract; fair default single-thread q22 wall -8.06%, q16 wall -0.59%."
compat: "Only compact-lazy exact layouts dispatch; generic fallback remains for all other schemas, row offsets/lazy decode, CRLF, EOF and error semantics stay identical."
---

# W83: dedicated compact-lazy raw tile scanners for mixed layouts

## Summary

- W78/W82 profiles showed mixed compact-lazy scans remain expensive: q16
  part [SKIP,STR,STR,I32] ~40ms and q22 orders [SKIP,DATE] ~17ms.
- W83 adds two compact-lazy tile scanners with exact layout gating and
  row_offsets maintenance, preserving lazy decode contract and arbitrary
  tile boundaries (field_start/row_start updated before yield).
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU): SF1 q22 wall 62.0 -> 57.0 ms (-8.06%);
  SF10 q16 wall 389.8 -> 387.5 ms (-0.59%); total CPU tracks wall;
  maxRSS neutral. Execution paired CPU q22 -4.06%, q16 -1.03%.
- q16/q22 outputs match W82 byte for byte. Changed instrumented executable
  C lines: 13/13 (100.0%).

## Geometry

```text
+------------------------------+
| compact-lazy tile next       |
+------------------------------+
               |
               v
+------------------------------+
| exact mixed layout gate      |
+------------------------------+
               |
               v
+------------------------------+
| dedicated row+offset parse   |
+------------------------------+
```

## Evidence

| Check                 | Result                            |
| --------------------- | --------------------------------- |
| SF1 q22 wall          | 62.0 -> 57.0 ms (-8.06%)          |
| SF10 q16 wall         | 389.8 -> 387.5 ms (-0.59%)        |
| Total process CPU     | 62.0->57.0 / 389.7->387.4 ms      |
| maxRSS q22/q16        | 105.8->106.0 / 462.6->461.7 MB    |
| Exact outputs         | q22 and q16 byte-identical vs W82 |
| Changed-line coverage | 13/13 (100.0%)                    |

## Decision log

| Observation                               | Decision                                |
| ----------------------------------------- | --------------------------------------- |
| q16/q22 lazy raw scans mixed types        | Exact compact layout scanners           |
| Lazy decode consumes row_offsets          | Maintain row offsets and metadata       |
| Tile yield can occur mid-row stream       | Update row_start and field_start        |
| Errors/lazy semantics must stay identical | Reuse parsers and differential fixtures |

## Verification gates

- Local and v41 make test / make test-filc passed.
- Added compactmix4/compactmix2 fixtures: tile metadata, row_offsets,
  lazy decode values, CRLF and no-newline EOF.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-compactmix-2026-12-31/fair-ab.json.

## Boundaries and next

- Only exact [SKIP,STR,STR,I32] and [SKIP,DATE] compact layouts dispatch;
  all other lazy/compact and generic schemas stay on existing paths.
- Next: evaluate compact mixed layouts for other high-volume scans and
  memory footprint reductions under fair single-thread.
