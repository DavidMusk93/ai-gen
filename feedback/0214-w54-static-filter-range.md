---
id: "0214"
title: "W54: precompile static raw filter field checks and skip redundant final filter pass"
status: done
priority: P1
area: [raw, scan, filter, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Replace per-field leaf-array scans and repeated parsing in static raw prechecks with per-tile single/range descriptors, and skip the generic final filter pass when every static leaf was already checked."
compat: "Exact numeric comparisons, malformed-field unknown handling, runtime filter behavior, row slices and field-count errors stay unchanged; two-sided comparisons with overflow bounds fall back to the generic leaf loop."
---

# W54: precompile static raw filter field checks and skip redundant final filter pass

## Summary

- Static raw filters previously rescanned the leaf array for every field,
  parsed the field once, then rescanned leaves again; surviving rows also
  re-parsed every leaf in the generic final filter pass.
- W54 compiles per-tile field descriptors: single leaves use one parse and
  direct comparison, and two-sided numeric leaves collapse to one inclusive
  range check after handling GT/LT constants and INT64 boundary guards.
  Non-range, mixed-type or larger leaf groups keep the generic leaf loop.
- Kept rows skip the redundant generic filter pass when all static leaves map
  to fields and no runtime bitmap is active; runtime filters and unmapped
  leaf columns still run the generic path.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-static-filter-range-2026-12-30/paired-ab.json:
  q6 SF1 execute +12.25% total +11.83%, SF2 execute +17.20% total +16.51%.
- Final binary SHA-256:
  6eec79029031e2bdfabe5a9df8e57fd13baffacb8b9d1da78d24bdce60fdca99.
- Changed-line coverage is 116/116 executable changed C lines (100%) measured
  with gcov over test_raw; added tests cover range pairs, GT/LT boundary
  fallbacks, mixed-type pairs and unknown-type conservative passes.

## Geometry

```text
old static raw precheck
  field text -> scan leaf array -> parse -> scan leaf array -> final pass parse
new static raw precheck
  field text -> per-tile descriptor -> parse once -> range/direct compare
               -> kept rows already satisfy every static leaf
```

## Evidence

| Query | Scale | Implementation         | Paired exec | Total elapsed |
| ----- | ----- | ---------------------- | ----------: | ------------: |
| q6    | sf1   | descriptor + skip pass | +12.25%     | +11.83%       |
| q6    | sf2   | descriptor + skip pass | +17.20%     | +16.51%       |

- q6 SF1 execute median 177.724 -> 156.609 ms; SF2 382.547 -> 315.998 ms.
- The generic leaf loop remains for three or more leaves, mixed types and NE
  pairs; range conversion refuses GT INT64_MAX and LT INT64_MIN.
- Added test_raw fixtures assert single, range pair, NE fallback, GT MAX and
  LT MIN guards, mixed-type pair fallback and unknown-type conservative pass.

## Decision log

| Observation                                             | Decision                                     |
| ------------------------------------------------------- | -------------------------------------------- |
| Every filtered field rescanned the leaf array twice     | Build per-field leaf masks and descriptors   |
| Common predicates are pairs like GE/LT or GE/LE         | Collapse valid pairs to one inclusive range  |
| Bounds can overflow at integer limits                   | Reject conversion and fall back to leaf loop |
| Kept rows already passed all static leaf prechecks      | Skip generic final filter when safe          |
| Runtime bitmap or unmapped leaf column still needs work | Keep generic raw_filter_keep fallback        |

## Verification gates

- make test, test_rel_kernel, lint-docs, check-public-tree, git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 116/116 (100%) measured with gcov over test_raw.

## Boundaries and next

- Descriptor fast paths cover numeric single comparisons and valid two-sided
  bounds only; other leaf shapes use the generic path unchanged.
- Static prechecks remain conservative: malformed numeric fields are unknown
  and pass to the generic filter rather than rejecting.
- Next: extend early precheck descriptors to projection-heavy string scans
  only after rebuilding filtered-loop string comparisons without per-row PLT
  memcmp overhead.
