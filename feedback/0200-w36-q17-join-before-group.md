---
id: "0200"
title: "W36: join filtered part keys before grouping to enable q17 runtime bitmap"
status: done
priority: P0
area: [fullchain, plan, join, group, runtime-filter, bitmap, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Reorder q17 to join the 204-row filtered part key set into lineitem before grouping, making the lineitem scan a single-consumer chain so the existing runtime join-key bitmap prefilters 6M rows and removes the redundant full lineitem group pass."
compat: "Query answer, oracle, schema types and existing runtime bitmap/profile semantics stay unchanged; only q17 plan node wiring changes and no query-name kernel branches are added."
---

# W36: join filtered part keys before grouping to enable q17 runtime bitmap

## Summary

- q17 previously grouped all 6M lineitem rows (41 ms) and then probed the
  lineitem scan again against the 204-row filtered part build; the shared
  scan fanout prevented the runtime join-key bitmap from attaching.
- Reordering q17 to join filtered part keys into lineitem first makes the
  lineitem scan a single-consumer chain; W33/W34/W35 runtime bitmap now
  prefilters the scan to about 6,088 candidate rows and the grouped average
  covers only the selected 204 parts.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified every
  timed run; receipt under
  `docs/receipts/sf1-q17-join-before-group-2026-12-29/paired-ab.json`:
  q17 SF1 execute `257.4 -> 132.2 ms` (paired `+50.76%`, total `+45.43%`),
  q17 SF2 `521.9 -> 238.0 ms` (`+53.73%`, total `+52.18%`).
- q18 guard keeps its runtime bitmap path and exact answer; paired execute
  ratio is noisy `-5.55%`, total `-6.72%`, recorded without causal claim.

## Geometry

```text
+------------------------------------------------------+
| old q17                                              |
| lineitem scan 6M -> group 200k -> join part 204      |
|                      \-> join part 204 -> filter     |
| shared scan fanout blocks runtime bitmap             |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new q17                                              |
| part filter 204 + lineitem scan 6M -> join 3         |
| runtime bitmap keeps 6,088 -> group 204 -> join 5    |
| filter quantity < avg -> sum extended price          |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation                  | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | ------------------------------- | ----------------- | ------------------: | ------------: |
| q17   | sf1   | join filtered part before group | 257.4 -> 132.2 ms | +50.76%             | +45.43%       |
| q17   | sf2   | join filtered part before group | 521.9 -> 238.0 ms | +53.73%             | +52.18%       |
| q18   | sf1   | runtime bitmap guard check      | 164.9 -> 177.4 ms | noisy -5.55%        | -6.72%        |

- Profile pass, core 31: candidate q17 lineitem scan is the chain raw filtered
  scan with `scan_runtime_filter=1` and 6,087 kept rows; old q17 had a full
  lineitem group node about 41 ms plus a 15 ms full probe join, both now below
  0.2 ms.
- Exact oracle verified on all 66 timed runs and all 44 TPC-H raw mirrors.

## Decision log

| Observation                                                               | Decision                                                                |
| ------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| q17 grouped 6M lineitem rows then probed the same scan against 204 parts  | Join filtered part key set before grouping so only selected parts group |
| Shared scan fanout prevented runtime join-key bitmap in W33/W34/W35       | Single-consumer chain scan now attaches existing runtime bitmap         |
| Grouped average for filtered part keys equals restricted lineitem average | Keep exact aggregate and quantity filter expressions unchanged          |
| q18 guard ratio negative while its plan and runtime flags are unchanged   | Record noisy guard without attributing it to the q17 wiring             |

## Rejected during W36

- Adding a q17-specific kernel or query-name branch: existing runtime bitmap
  and generic group/join kernels already cover the rewritten plan.
- Filtering the shared scan directly by part key: unsafe for the old group
  consumer; reordering the join is the general equivalent and removes the
  fanout instead.
- Changing runtime bitmap skew/build/span gates: W35 q18 win and W34 q7 guard
  stay unchanged.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, Python tests,
  `make lint-docs`, `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors exact oracle with candidate binary
  `d03df9d85eaa33a4e3dadeb08a73f61a2d403fec9de076752eca69d3eff3e64d`.
- Changed C line coverage measured with gcov over `test_rel` q17 plan test.
- `code-lint`, `mr-lint` and `nmem-lint` pass on changed files and PR body.

## Boundaries and next

- q17 plan node count and node indices remain 9/8; scan/filter/join/group
  schema types and expressions are unchanged.
- Runtime bitmap semantics and admission gates are unchanged from W34/W35.
- Next targets: scan delimiter/parse kernel and filtered-scan payload slice
  stores with explicit paired proof.
