---
id: "0090"
title: "Branchless byte staging and SWAR packing for the semi-join membership rebuild"
status: done
priority: P1
area: [join, multi-table, semi-join, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Remove the unpredictable branch and same-word store-forwarding chain in the timed semi-join membership rebuild, which is single-threaded even in the four-thread Q3 arm"
compat: "Membership bits, key range and all join results are unchanged. The semi set owns a padded byte staging buffer alongside the bitset; generic/multi-predicate and manually constructed sets retain the direct bitset path. Two-table paths are untouched."
---

# Branchless byte staging and SWAR packing for the semi-join membership rebuild

## Summary

Round 0089 exposed the single-threaded semi-join membership rebuild as a
real share of full Q3: about 0.54/1.05 ms at SF1/SF2 single-thread and about
0.54 ms of the 3.81 ms SF1 four-thread candidate total, because the

grid timed visit rebuilds the membership bits once per candidate visit while
four workers parallelize only the kernel.

The old single-predicate fill had two costs on every qualifying row: a
data-dependent branch on the segment comparison, and read-modify-write into
a 18.75 KB bitset whose words are updated consecutively when

`c_custkey` is dense/sequential, creating a store-forwarding chain.

A standalone diagnostic measured scalar bitset fill 0.440/0.894 ms,
branchless bitset 0.316/0.633 ms, and a branchless byte staging buffer
0.126/0.253 ms at SF1/SF2 for the same 150k/300k-row customer table.

The promoted implementation keeps the kernel-facing dense bitset exactly as
before, but stages one 0/1 byte per key in a padded `scratch` buffer owned by
`aigen_join_semi`:

- `aigen_join_semi_prepare` allocates `words * 64` staging bytes next to the
  bitset (rounded up so the packer can always load 8 bytes safely).
- `aigen_join_semi_fill` clears the staging bytes, writes each row's predicate
  result with a branchless range-checked byte OR, then packs each 64-byte word
  with eight SWAR multiplies (`value * 0x0102040810204080 >> 56`) into the
  bitset. Generic/multi-predicate and manually constructed sets without a
  scratch buffer keep the previous direct-bitset path.
- No `aigen_join_io`, kernel codegen or two-table protocol changes; bits,
  range and results are identical.

Paired alternating A/B (7 rounds, predeclared 1% margin, base = merged main
`11e382c`, candidate = this change, pinned core 16 for t1 and cores 16-19 for
t4):

| Scenario       | Base median | Candidate median | Change | Wins | semi phase (base -> cand) |
| -------------- | ----------: | ---------------: | -----: | ---: | ------------------------: |
| Q3 full SF1 t1 | 12.245 ms   | 11.871 ms        | -3.05% | 7/7  | 0.539 ms -> 0.256 ms      |
| Q3 full SF2 t1 | 25.356 ms   | 24.684 ms        | -2.65% | 7/7  | 1.048 ms -> 0.514 ms      |
| Q3 full SF1 t4 | 3.748 ms    | 3.422 ms         | -8.70% | 7/7  | included in total         |
| Q3 full SF2 t4 | 7.477 ms    | 6.947 ms         | -7.08% | 7/7  | included in total         |

The join kernel stage itself is unchanged within noise (SF1 t1 11.873 ->
11.894 ms, +0.18%), so the win is the semi phase, amplified in the four-thread
arm where it is serial.

The refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-semi-pack-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 12.131 ms     | 49.339 ms    | 0.245873 | 4.07x   |
| Q3 full SF2 t1 | 24.799 ms     | 98.400 ms    | 0.252025 | 3.97x   |
| Q3 full SF1 t4 | 3.426 ms      | 21.313 ms    | 0.160764 | 6.22x   |
| Q3 full SF2 t4 | 6.944 ms      | 37.286 ms    | 0.186238 | 5.37x   |
| Q1 SF1         | 5.850 ms      | 247.785 ms   | 0.023609 | 42.4x   |
| Q1 SF2         | 11.614 ms     | 490.407 ms   | 0.023682 | 42.2x   |
| Q6 SF1         | 2.785 ms      | 23.704 ms    | 0.117480 | 8.51x   |
| Q6 SF2         | 5.584 ms      | 46.418 ms    | 0.120291 | 8.31x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`a23be14836f320ec39b2474042f07f6bbbaaa9e29df6f74f6016ee1790e14d8c`, eight

wins, geometric mean 0.104897 (9.53x), worst 0.252025, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The previous 0089 suite receipts remain archived at
`docs/receipts/tpch-suite-fullq3-complete-2026-12-19/`; the 0088 two-table
receipts remain at `docs/receipts/tpch-suite-fullq3-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[customer(c_mktsegment='BUILDING')]
        |
[clear padded 64-byte-per-word staging bytes]
        |
[branchless single-predicate scan: scratch[offset] |= keep]
        |
[SWAR pack 8 groups per word: bits[w] = gather(value * 0x0102040810204080)]
        |
[existing kernel membership test on orders.o_custkey]
        |
[t1 bench total and t4 grid timed visit include the rebuild]
```

## Code targets

| Target                                                  | Change                                                                                     |
| ------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| `include/aigen_join.h`                                  | `aigen_join_semi` owns a padded `scratch` staging buffer                                   |
| `src/aigen_join.c`                                      | Branchless typed single-predicate scan, SWAR packer, allocation/release, fallback retained |
| `feedback/0090-semi-fill-scratch-pack.md`               | This note                                                                                  |
| `docs/receipts/tpch-suite-fullq3-semi-pack-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                               |

## Verification gates

- `test_join`: 2 exact cases including i8/i32/f64/conjunctive semi predicates
  and repeat fill; local Fil-C passes the same pure-C join module.
- Paired A/B: 7/7 wins in all four scenarios, -2.65% to -8.70% total, semi
  phase roughly halved, join kernel unchanged within noise.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.104897 (9.53x), 8 wins, `complete_tpch_queries=[q1,q3,q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                                                       | Decision                                                                                          |
| ------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| Semi rebuild is single-threaded even in the four-thread arm                                       | Treat it as a timed phase target rather than a kernel micro-optimization                          |
| Standalone fill benchmark: bitset scalar 0.44 ms, branchless bitset 0.32 ms, byte staging 0.13 ms | Stage bytes branchlessly and pack into the unchanged bitset with SWAR                             |
| Paired A/B wins -3.05%/-2.65% t1 and -8.70%/-7.08% t4, all 7/7, margin 1%                         | Promote; join kernel stage is unchanged, win comes from semi phase                                |
| Complete suite geomean improves 0.108480 -> 0.104897 (9.22x -> 9.53x)                             | Refresh suite under a new directory and keep 0089 receipts archived                               |
| Byte staging buffer is 150 KB/300 KB per SF                                                       | Keep it owned by the callers' semi set and clear only the timed phase; acceptable measured memory |

## Remaining Unknowns

- The semi rebuild is still a serial stage (about 0.27/0.56 ms t1); fusing it
  into the kernel or parallelizing across rows/keys could help the four-thread
  arm, but writes to the shared bitset would need partitioning.
- Only 3 of 22 TPC-H queries are represented; `general_sota` remains false.
- The merge position chain remains the single-thread limiter from 0087.
- The four-thread full Q3 still uses the promoted parallel blockpass candidate;
  semi-specific kernel variants have not yet been swept.
