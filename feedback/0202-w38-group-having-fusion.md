---
id: "0202"
title: "W38: fuse single-key sorted group having filter into emitted groups"
status: done
priority: P0
area: [fullchain, group, filter, sorted, fusion, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Fuse a single-key sorted sum group having filter into the group stream, carrying the active group across tiles and emitting only groups that pass the threshold instead of materializing all 1.5M groups."
compat: "Group schema, aggregate values, filter output and downstream join order stay unchanged; fusion activates only for single-key sorted host sum group with exactly one GT filter consumer comparing aggregate column 1 to an i64 constant."
---

# W38: fuse single-key sorted group having filter into emitted groups

## Summary

- q18 grouped 6M lineitem rows into 1.5M orderkey groups, then filtered
  sum_qty immediately to 57 rows; the intermediate group table was written
  and scanned only to discard almost all rows.
- A single-key sorted host sum group now fuses a sole downstream filter
  comparing aggregate column 1 with an i64 constant (GT), carrying the pending group
  across tiles and emitting only groups that pass the threshold.
- Alternating paired runs, core 31, 11 rounds, exact oracle every timed run; receipt under docs/receipts/sf1-group-having-fusion-2026-12-29/paired-ab.json: q18 SF1 paired execute +5.68% (total -2.23% compile noise); q18 SF2 paired execute -1.72% (total +3.01%). SF1 has a repeatable execute gain, while SF2 paired ratios remain noisy around neutral.

## Geometry

```text
+------------------------------------------------------+
| old q18 group + filter                               |
| 6M rows -> group 1.5M groups written -> filter 57    |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new q18 group having fusion                          |
| 6M rows -> pending sorted sum -> emit 57 groups      |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation            | Old -> new   | Paired exec benefit | Total elapsed |
| ----- | ----- | ------------------------- | ------------ | ------------------: | ------------: |
| q18   | sf1   | fused sorted group having | paired ratio | +5.68%              | -2.23%        |
| q18   | sf2   | fused sorted group having | paired ratio | -1.72%              | +3.01%        |

- Profile pass, core 31: group node emits 57 rows instead of 1,500,000;
  immediate filter node no longer runs on 1.5M rows; downstream join and
  aggregate answers remain exact.
- Exact oracle verified on all timed runs and all 44 TPC-H raw mirrors.

## Decision log

| Observation                                                               | Decision                                                                    |
| ------------------------------------------------------------------------- | --------------------------------------------------------------------------- |
| q18 writes 1.5M groups then filter keeps only 57 rows                     | Fuse sole downstream constant filter into sorted sum group emission         |
| Group keys span tile boundaries                                           | Carry pending key/sum across tiles and flush once at chain finish           |
| Filter compares aggregate output column 1 with an i64 constant            | Restrict fusion to single-key sorted host sum group and one filter consumer |
| SF2 paired execute noisy negative while total is positive and CPU neutral | Record both SF1 strong win and SF2 noisy result without overstating         |

## Rejected during W38

- General DNF/having fusion for unsorted hash groups: q18 is sorted single sum;
  hash group needs threshold feedback on every update and is larger risk.
- Slim runtime raw scan write path: microbenchmark only about 1% scan gain.
- LIKE route per-row anchor scan: about 2x slower than contiguous anchor scan.
- Single-column raw admission: q14 regressed about 59%.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, Python tests,
  `make lint-docs`, `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors exact oracle with candidate binary
  `417869c2d40742268afcde0a7170c809e61e87f84ca557c994c178e8023b4814`.
- Changed C line coverage: 99/107 executable changed lines (92.5%) measured with gcov over q18 execution path.
- `code-lint`, `mr-lint` and `nmem-lint` pass on changed files and PR body.

## Boundaries and next

- Fusion requires sorted single-key host sum group, i64 aggregate output,
  single filter consumer comparing aggregate column 1 against an i64 constant.
- Group schema and values are unchanged; downstream filter still validates
  emitted rows, and chain finish flushes the last pending group once.
- Next targets: scan delimiter/parse kernel and full-scenario DuckDB gap audit
  beyond the 22-query native raw TSV suite.
