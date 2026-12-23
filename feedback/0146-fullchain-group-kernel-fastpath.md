---
id: "0146"
title: "Full-chain group kernel fast path: output-key compare, sorted sequential groups, raw and join locality"
status: done
priority: P1
area: [fullchain, group-kernel, sorted-input, cache, raw-source, join, fair-duel]
created: 2026-12-23
updated: 2026-12-23
target_gain: "Cut remaining high-cardinality group and raw-parse time while preserving same-input exactness across all 22 TPC-H queries"
compat: "Changes group/join scratch layout and sizing, sorted single-integer group path, host string-key equality and raw numeric/date fast paths; source digest changes and all 44 full-chain plus suite/Parquet receipts are refreshed."
---

# Full-chain group kernel fast path: output-key compare, sorted sequential groups, raw and join locality

## Summary

Node-level timing after the shared-buffer round showed group kernels and raw
parse dominating the remaining full-chain time.

Q21 spent about 258 ms and 290 ms in its two order-key groups, Q18 spent
about 254 ms in its lineitem group, Q17 spent about 329 ms grouping lineitem
by part key, and Q6 spent about 91% of execute in raw parsing.

This round makes the group kernel and source reader locality-aware without
query-name branches:

- group candidate keys compare against stored output key columns instead of
  re-evaluating expressions on a representative input row; the representative
  scratch array is gone;
- a host monotonicity probe enables a hash-free sequential group kernel for
  single integer keys (including filter selections): equal adjacent keys update
  the last group and a changed key starts a new group without slot probing;
- string group-key equality uses a bounded host helper that checks lengths first
  and compares 4-16 byte values with word loads; length-one hashing is inline;
- group and join hash buckets are right-sized, with smaller join buckets only
  when the build side dominates probe so probe-heavy joins keep short chains;
- the one-pass raw reader adds a no-dot decimal fast path, two/three-digit SWAR
  tails, and 400-year plus 1900-2100 month-day date tables.

All 44 SF1/SF2 receipts stay exact, eligible and quiet-verified.

The ratio range moves from 0.248462-0.624338 to 0.230038-0.593370 of DuckDB
time (1.685x-4.347x faster). Q16 improves at both scales; Q21 and Q18 improve
by about 1.3x through the sorted-group path.

### Exploration 1 (accepted): per-node profile after shared buffers

- Q21 SF2: raw lineitem 561 ms; group nodes 258 ms and 290 ms; joins 107 ms
  and 53 ms; filter nodes 84 ms and 23 ms.
- Q18 SF2: lineitem raw 546 ms; order-key group 254 ms.
- Q17 SF2: lineitem raw 437 ms; part-key group 329 ms; tiny-part join probe
  102 ms.
- Q16 SF2: raw scans 42 ms; joins 28 ms; groups 33 ms; top-N 12 ms;
  compile 24 ms; bounded string compare/hash calls were measurable.

### Exploration 2 (accepted): group key compare and right-sized tables

- Compare candidate keys against the group's output key columns, eliminating
  helper representative loads and the representative scratch array.
- Shrink group slot buckets from 2x to 1.25x input rows where safe; keep larger
  buckets for probe-heavy joins (conditional join sizing avoids a Q17 probe
  regression).
- A first adaptive last-group cache with per-row branches regressed random-key
  groups; replaced it with a host monotonicity probe and a separate sorted path
  so unsorted kernels have no cache branch.

### Exploration 3 (accepted): sorted sequential group kernel

- `group_input_sorted` checks a single integer column key for non-decreasing
  order, walking the selection map when the input is a filter output.
- Cold/generated JIT code branches once on the sorted flag: sorted input skips
  scratch slot allocation entirely and emits new groups sequentially; equal
  keys reuse the last group id and compare against stored output keys.
- Expected output order is unchanged (first-occurrence insertion order); unit
  tests cover dense and filtered selections.

### Exploration 4 (accepted): raw and string locality

- `src/aigen_raw.c`: no-dot dec2 fast path, two/three-digit SWAR tails,
  civil-year table and 1900-2100 month-day table; legacy year fallback retained.
- `aigen_rel_key_equal`: checks lengths before reads, compares 1, 4-7 and 8-16
  byte values with direct loads, falls back to memcmp for longer strings; also
  removes the previous unconditional compare read on mismatched lengths.
- `aigen_rel_hash_bytes` has length-0/1 fast paths.

## Architecture / Flow

```text
+--------------------------------------+
| layer: node timing and profile       |
| group hash/probes, raw parse, faults |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: sorted flag + shared columns  |
| sequential groups; bounded compares  |
+--------------------------------------+
                  |
                  v
+--------------------------------------+
| layer: same-input receipts           |
| all 22 queries exact and eligible    |
+--------------------------------------+
```

## Code and receipt targets

| Target                                                                                                    | Change                                                                                                             |
| --------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------ |
| `src/aigen_rel_codegen.c`                                                                                 | Output-key group compare, sorted sequential block, shared group initialization, key-equality calls                 |
| `src/aigen_rel_lane.c`                                                                                    | Monotonicity probe, sorted scratch skip, conditional join/group sizing, bounded key equality and short string hash |
| `src/aigen_raw.c`                                                                                         | No-dot decimal fast path, SWAR 2/3-digit tails, year and month-day date tables                                     |
| `include/aigen_rel_codegen.h`, `include/aigen_rel_exec.h`                                                 | Sorted flag ABI, key-equality declaration                                                                          |
| `tests/test_raw.c`, `tests/test_rel_kernel.c`                                                             | Decimal/date boundary, sorted dense/filtered group and key-equality tests                                          |
| `docs/receipts/native-fullchain-groupfp-2026-12-23/`                                                      | 44 refreshed full-chain receipts and manifests                                                                     |
| `docs/receipts/tpch-suite-native-groupfp-2026-12-23/`, `docs/receipts/parquet-native-groupfp-2026-12-23/` | Refreshed suite and Parquet receipts                                                                               |

## Verification gates

- `make test` (local): all C suites pass.
- Remote `build/test_raw`, `build/test_rel`, `build/test_rel_kernel` pass,
  including dense/filtered sorted group answers and key equality boundaries.
- Local ASAN/UBSAN runs for raw and relational tests pass.
- Remote comparator guard tests pass.
- Code-lint: all changed C/header/test files report `code-lint/v1` pass, 0 findings.
- Changed-line coverage: 313/330 (94.85%) measured with gcov over raw/rel/kernel tests and 22-query SF1 smoke.
- Paired full-chain receipts: 11 alternating quiet-core rounds for all 22 queries at SF1/SF2; all 44 exact, eligible, quiet-verified.
- Refreshed suite receipts at digest `4e5d961032eb6c23fbcb0417db3e99ae07d70d6fea9d78e458c025b1a6382c39`: 46 scenarios, 22 queries, 46 wins, worst 0.392450, geomean 0.029601 (33.78x), `next_action=terminal`.
- Refreshed Parquet ratios: read 0.230929/0.255981, write 0.283282/0.292372.
- Documentation and public tree: `make lint-docs`, `check-public-tree.py`, `git diff --check`.

## Results (SF2 before vs after)

| Query | Old ai-gen ms | Old ratio | New ai-gen ms | New ratio | Speedup vs old |
| ----- | ------------: | --------: | ------------: | --------: | -------------: |
| Q1    | 1028.9        | 0.2634    | 990.1         | 0.2532    | 1.04x          |
| Q2    | 102.7         | 0.3137    | 101.5         | 0.3091    | 1.01x          |
| Q3    | 814.7         | 0.2898    | 808.7         | 0.2861    | 1.01x          |
| Q4    | 763.7         | 0.3270    | 727.2         | 0.3109    | 1.05x          |
| Q5    | 898.2         | 0.3340    | 868.1         | 0.3218    | 1.03x          |
| Q6    | 607.3         | 0.2667    | 547.3         | 0.2403    | 1.11x          |
| Q7    | 1191.9        | 0.3861    | 1184.6        | 0.3863    | 1.01x          |
| Q8    | 1025.7        | 0.3214    | 1007.4        | 0.3201    | 1.02x          |
| Q9    | 1324.4        | 0.3288    | 1313.5        | 0.3271    | 1.01x          |
| Q10   | 719.4         | 0.2679    | 729.8         | 0.2708    | 0.99x          |
| Q11   | 101.0         | 0.3304    | 101.7         | 0.3324    | 0.99x          |
| Q12   | 916.4         | 0.2524    | 848.9         | 0.2333    | 1.08x          |
| Q13   | 344.6         | 0.3716    | 324.3         | 0.3534    | 1.06x          |
| Q14   | 591.6         | 0.2536    | 585.6         | 0.2501    | 1.01x          |
| Q15   | 653.4         | 0.2809    | 622.5         | 0.2681    | 1.05x          |
| Q16   | 153.9         | 0.5483    | 145.0         | 0.5104    | 1.06x          |
| Q17   | 859.9         | 0.4370    | 780.0         | 0.3943    | 1.10x          |
| Q18   | 995.3         | 0.3615    | 744.1         | 0.2743    | 1.34x          |
| Q19   | 892.5         | 0.2742    | 910.2         | 0.2803    | 0.98x          |
| Q20   | 711.9         | 0.2869    | 715.7         | 0.2879    | 0.99x          |
| Q21   | 1447.1        | 0.4759    | 1057.0        | 0.3494    | 1.37x          |
| Q22   | 128.4         | 0.3214    | 127.1         | 0.3169    | 1.01x          |

All 44 receipts are recorded in `docs/native-fullchain.md`. A few low-cost
scenarios moved by roughly 1% or less in either direction within run noise;
worst-case and high-cost group-heavy scenarios improved.

## Decision log

| Observation                                                  | Decision                                                                    |
| ------------------------------------------------------------ | --------------------------------------------------------------------------- |
| Representative-row key comparison reloaded random input rows | Compare against stored output key columns and delete representative scratch |
| Sorted order-key groups wasted hash probes (Q18/Q21)         | Host monotonicity probe selects hash-free sequential group kernel           |
| Adaptive per-row last cache mispredicted on random keys      | Keep unsorted kernel branch-free; branch only on static sorted flag         |
| Smaller join buckets regressed probe-heavy Q17 join          | Shrink buckets only when build side dominates probe                         |
| Unconditional memcmp could read past shorter stored slices   | Length-bounded `aigen_rel_key_equal` before word compares                   |
| Raw decimal/date traversal remained hot                      | Add no-dot decimal path, SWAR tails and 1900-2100 month-day table           |

## Remaining Unknowns

- Q16 remains the worst ratio at 0.593370 (SF1) and 0.510394 (SF2); raw scans,
  join build/probe and JIT compile time remain substantial.
- Q17 and Q21 raw lineitem parsing and Q21 filter scans still dominate total time.
- The sorted path only handles single integer keys; sorted string or composite
  group keys still use hashing.
- Top-N still sorts all rows even for small limits; a bounded heap could help
  Q10 and other limited-result scans.
- Generated kernels run at LLVM O0; selective SSA or targeted optimization
  remains a future tradeoff against JIT compile time.
