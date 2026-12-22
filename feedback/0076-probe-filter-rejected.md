---
id: "0076"
title: "Probe predicate row compaction rejected: duplicate scan and sparse conditional selectivity"
status: rejected
priority: P1
area: [join, algorithm, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Filter probe rows once into a compact index list before sorted merge and skip probe-predicate evaluation in the match loop"
compat: "Rejected and reverted; no plan or ABI fields remain."
---

# Probe predicate row compaction rejected

## Summary

The next sorted-merge direction after feedback 0075 was a probe-side
prefilter: compute the probe predicate with a 32-row branchless mask,
compact passing row indices into scratch, then let sorted merge scan only

those indices and skip probe-predicate checks in the match loop.

The implementation passed the kernel gate, but a 3-round SF1 smoke grid
measured the candidate at **29.539 ms** against the build-mask champion at
**25.967 ms**, a **+13.8%** regression (relMAD 0.004/0.012, both exact

and eligible; archived as `smoke-probefilter-sf1.json` in task scratch). The
candidate was reverted.

## Why the first-principles estimate was wrong

The initial argument looked at the global predicate pass rate: Q3 SF1 has
6,001,215 probe rows and the probe predicate (`l_shipdate > 9203`) passes
about 3,244,304 of them (54%), so prefiltering looked like halving

merge work. The kernel stats reveal the conditional selectivity instead:

- passing build groups: **726,663** of 1,500,000 orders;
- joined rows after both predicates: **151,291**, only about 5% of the probe
  rows that match a passing build key.

Sorted merge does not evaluate the probe predicate during key skipping or on
unmatched probe rows; it evaluates it only inside the match loop when a
probe key actually equals the current build key.

The prefilter therefore evaluated the probe predicate on all 6M probe rows
(roughly twice as many predicate checks in practice), wrote 3.24M `int32_t`
indices (about 13 MB at SF1) and read them back, and replaced

sequential probe-row access with indexed loads. The extra mask pass and
index traffic cost more than the skipped match-loop checks.

```text
graph: flat
[build mask: 726k passing groups]
                         |
[probe rows 6M sequential: skip key < build, match key == build]
                         |
[matched rows ~2.9M: evaluate probe predicate; 151k accumulate]
                         |
[current champion: 25.967 ms, one sequential pass]
```

```text
graph: flat
[scan all 6M probe rows: predicate mask]
                         |
[compact 3.24M passing indices (13 MB write)]
                         |
[indirect merge only over the index list]
                         |
[measured 29.539 ms: +13.8%, extra pass and scratch traffic]
```

## Code targets

| Target                                   | Change                                                     |
| ---------------------------------------- | ---------------------------------------------------------- |
| probe-filter experiment branch           | Reverted after smoke measurement; no merged code or fields |
| `smoke-probefilter-sf1.json`             | Archived rejected measurement in task scratch              |
| `feedback/0076-probe-filter-rejected.md` | This rejected decision note                                |

## Verification gates

- Experimental kernel gate passed exactness before measurement (six sorted
  merge cases, 1,500 groups each).
- 3-round paired SF1 smoke grid: both arms exact/eligible; build-mask 25.967 ms
  vs probe-filter 29.539 ms.
- Reverted cleanly before feedback 0077; final suite and gates belong to the
  build-mask lowering change.

## Decision log

| Observation                                                       | Decision                                                               |
| ----------------------------------------------------------------- | ---------------------------------------------------------------------- |
| Global probe predicate passes 54% of all probe rows               | Initially considered prefiltering probe rows into a compact index list |
| Conditional joined rows are only 151,291 of ~2.9M matched rows    | Sorting probes before matching would offer no extra selectivity        |
| Sorted merge already evaluates probe predicate only on matches    | Prefilter duplicates predicate work over unmatched probe rows          |
| Smoke grid measured +13.8% regression with extra pass and scratch | Revert candidate and return to the measured build-mask cost split      |
