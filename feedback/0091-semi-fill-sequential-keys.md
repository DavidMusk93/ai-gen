---
id: "0091"
title: "Full-domain dense range and sequential key staging for the semi-join rebuild"
status: done
priority: P1
area: [join, multi-table, semi-join, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Remove the per-row range check from the timed semi membership scan and write sequential customer keys directly by row index"
compat: "Bits, key semantics and all join results are unchanged. When the full inner key domain fits the dense bound the range covers all inner keys, so the staging scan drops per-row range checks and can use direct row indexing when keys equal key_min + row; oversized domains keep the prior passing-key range and range-checked fallback."
---

# Full-domain dense range and sequential key staging for the semi-join rebuild

## Summary

Round 0090 left the semi membership rebuild at about 0.26/0.52 ms (SF1/SF2
single-thread), still single-threaded inside the four-thread arm.

The staging loop still paid a per-row range check and an indexed offset
calculation even though TPC-H customer keys form a dense sequential domain.

This round changes `aigen_join_semi_prepare` to derive the dense range from
the full inner key domain when it fits `AIGEN_JOIN_SEMI_MAX_KEYS`:

- The staging scan then guarantees every inner key lies in the range, so it
  writes `scratch[offset] |= keep` without a per-row range check.
- Prepare detects `keys[row] == key_min + row` for every row and records
  `sequential_keys`. For sequential inner keys the staging scan writes
  `scratch[row] = keep` directly, avoiding the key-column load and offset math.
- Domains too large for the dense bound retain the previous passing-key range
  and generic range-checked bitset fallback; multi-predicate sets still use
  the generic path.

Paired alternating A/B (11 rounds, predeclared 1% margin, base = merged main
`e16730a`, candidate = this change, pinned core 16 for t1 and cores 16-19 for
t4):

| Scenario       | Base median | Candidate median | Change | Wins  | semi phase (base -> cand) |
| -------------- | ----------: | ---------------: | -----: | ----: | ------------------------: |
| Q3 full SF1 t1 | 11.936 ms   | 11.743 ms        | -1.61% | 11/11 | 0.256 ms -> 0.097 ms      |
| Q3 full SF2 t1 | 24.785 ms   | 24.426 ms        | -1.45% | 11/11 | 0.518 ms -> 0.199 ms      |
| Q3 full SF1 t4 | 3.429 ms    | 3.263 ms         | -4.85% | 10/11 | included in total         |
| Q3 full SF2 t4 | 6.957 ms    | 6.578 ms         | -5.45% | 11/11 | included in total         |

A first 7-round run of this change showed -1.23%/-1.00% t1 and -4.30%/-4.51%
t4 with two host outliers on t4; the 11-round rerun above is clean and clears
the predeclared 1% margin at both scales and thread counts.

The refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-semi-seq-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 11.993 ms     | 49.150 ms    | 0.244020 | 4.10x   |
| Q3 full SF2 t1 | 24.494 ms     | 98.514 ms    | 0.248632 | 4.02x   |
| Q3 full SF1 t4 | 3.367 ms      | 21.231 ms    | 0.158575 | 6.31x   |
| Q3 full SF2 t4 | 6.580 ms      | 37.586 ms    | 0.175069 | 5.71x   |
| Q1 SF1         | 5.837 ms      | 251.721 ms   | 0.023190 | 43.1x   |
| Q1 SF2         | 11.598 ms     | 491.198 ms   | 0.023611 | 42.4x   |
| Q6 SF1         | 2.748 ms      | 23.698 ms    | 0.115974 | 8.62x   |
| Q6 SF2         | 5.631 ms      | 46.443 ms    | 0.121236 | 8.25x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`ea08369b9bb912c50777410df14960ca222b257b8685959572703ecc9aac7126`, eight

wins, geometric mean 0.103301 (9.68x), worst 0.248632, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0090 suite receipts remain archived at
`docs/receipts/tpch-suite-fullq3-semi-pack-2026-12-19/`; 0089/0088 suites
remain in their own directories.

## Architecture / Flow

```text
graph: flat
[prepare: min/max over full inner key domain]
        |-- range <= dense bound -> key range covers all keys; detect sequential_keys
        |-- else -> passing-key range + generic range-checked fallback
        v
[fill single predicate: clear padded byte staging buffer]
        |-- sequential_keys: scratch[row] = keep           (no key load / no offset)
        '-- indexed keys:    scratch[key - key_min] |= keep (no range check)
        v
[SWAR pack into dense bitset; existing kernel membership test unchanged]
```

## Code targets

| Target                                                 | Change                                                                              |
| ------------------------------------------------------ | ----------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                 | `sequential_keys` flag on `aigen_join_semi`                                         |
| `src/aigen_join.c`                                     | Full-domain range prepare, sequential detection, no-range/sequential staging macros |
| `tests/test_join.c`                                    | Sequential-key synthetic case plus existing i8/i32/f64/conjunctive semi coverage    |
| `docs/receipts/tpch-suite-fullq3-semi-seq-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                        |
| `feedback/0091-semi-fill-sequential-keys.md`           | This note                                                                           |

## Verification gates

- `test_join`: 2 exact cases including the sequential-key staging path and
  non-sequential/predicate variants.
- Paired A/B: 11/11 wins at t1 SF1/SF2, 10/11 and 11/11 at t4; semi phase
  roughly halved again, join kernel unchanged within noise.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`, geomean
  0.103301 (9.68x), 8 wins.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                              | Decision                                                                                           |
| ------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------- |
| Inner key domain fits dense bound and TPC-H customer keys are sequential | Use full-domain range and direct row-index byte writes; keep fallback for oversized/non-sequential |
| 11-round paired A/B: -1.61%/-1.45% t1, -4.85%/-5.45% t4                  | Promote; semi phase halved again and total improvements clear the 1% predeclared margin            |
| Suite geomean improves 0.104897 -> 0.103301 (9.53x -> 9.68x)             | Refresh suite under a new directory and keep 0090 receipts archived                                |
| Key staging still runs serially per timed visit                          | Leave parallel/fused semi rebuild as the next structural option                                    |

## Remaining Unknowns

- Semi rebuild is still serial (about 0.11/0.22 ms t1); parallelizing across
  key ranges or fusing into the kernel could help four-thread the most.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- The merge position chain remains the single-thread limiter from 0087.
- Four-thread full Q3 still uses the promoted parallel blockpass candidate;
  semi-specific kernel variants have not been swept.
