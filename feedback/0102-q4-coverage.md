---
id: "0102"
title: "Attribute build-filter t4 regression to probe codegen layout; add complete TPC-H Q4 coverage"
status: done
priority: P1
area: [join, multi-table, diagnostics, codegen, layout, predicates, tpch, q4, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explain the consistent four-thread build_filter_vec regression, record the codegen-layout lesson, revert the rejected prototype, and expand complete TPC-H coverage from 3 to 4 queries by adding Q4 with a column-to-column join predicate"
compat: "Adds aigen_predicate.right_column and join build/probe predicate rhs column pointers, plus a Q4 join bench/export/compare path. Existing Q1/Q3/Q6 plans and source paths are unchanged. The temporary build_filter_vec prototype is reverted; prior 0100/0101 receipts remain archived."
---

# Attribute build-filter t4 regression to probe codegen layout; add complete TPC-H Q4 coverage

## Summary

### 1. `build_filter_vec` anomaly attribution (prototype rejected and reverted)

Round 0101 rejected the combined build date+semi helper because t1 was only
sub-margin while four threads consistently regressed 5-6%. Round 0102 isolated
the cause:

- **Isolated helper work is faster.** The real-data 31-rep microbench of the
  combined AVX-512 predicate+membership gather is 20-24% faster than the
  baseline date-compare plus semi-helper split at both scales and thread
  counts. A 4-arg io-based helper (reading column pointers from `io`, avoiding
  the earlier 7-arg ABI) still reproduced the end-to-end grid verdict:
  t1 SF1 6.939 -> 6.968 ms (+0.42%, relMAD 0.006/0.005), t4 SF1
  1.968 -> 2.073 ms (+5.34%, relMAD 0.0042/0.0050).
- **Phase split localizes the regression to the probe phase.** Running the
  same t4 SF1 kernel with `run_probe=0` makes the combined helper **faster**
  than baseline in both repeats: 69.837 -> 67.779 us (-2.95%) and 68.044 ->
  66.658 us (-2.04%). With both phases enabled the same pair is 1.926 -> 2.025
  ms (+5.15%) and 1.935 -> 2.042 ms (+5.50%). Build work improves while
  unchanged probe work slows by about 100 us.
- **The JIT kernel changed layout and register allocation.** Dumping the two
  generated objects (archived as `.asm` receipts) shows baseline 3408 B with a
  0xe8 stack frame and the bfvec kernel 3168 B with a 0xd8 frame. The probe
  loop exposes the same source IR but LLVM assigns different callee-saved
  registers and inserts a longer no-match advance trampoline whose taken jumps
  cross the tail/match block (`jmp 0x720` -> `jne 0x440` vs baseline's short
  backward `jmp 0x530`). A JIT-entry NOP padding scan over 0..120 bytes swings
  both candidates by up to ~90% at bad alignments (e.g. pad 24: 3.73/4.00 ms;
  pad 64: 3.78/3.97 ms), confirming that the single giant JIT function is
  strongly layout-sensitive. Because the two kernels differ by 48 mod 64
  bytes, equal-pad shifts preserve their relative misalignment; the baseline
  stays ~6% ahead at every pad even though its own absolute speed changes.
- **Conclusion / lesson.** The t4 regression is not helper arithmetic, AVX-512
  frequency alone, or call ABI: shrinking the build-mask block perturbs
  whole-function register allocation and basic-block/jump layout of the hot
  probe loop. Build-side micro-optimizations in this JIT must be decided by
  end-to-end paired t1/t4 grids; a build-only or helper microbench victory is
  not sufficient. The prototype field/helper/candidates are reverted, and the
  4-arg io grid, phase-split receipts and disassemblies are archived under
  `docs/receipts/join-fullq3-build-filter-attribution-2026-12-19/`.

### 2. TPC-H coverage 3/22 -> 4/22: complete Q4 join

New engine capability: **column-to-column predicates**.

`aigen_predicate` gains an optional `right_column`; join validation resolves
matching i32/f64 columns on the same side, stores right-hand pointers in
`aigen_predicate_rhs[AIGEN_MAX_PREDICATES]`, and `aigen_join_io`

carries `build/probe_predicate_rhs_columns`.

Scalar predicate codegen loads the bound from the right column instead of a
constant; the vector mask builders reject rhs predicates so unsupported fast
paths cannot silently miscompile.

The semi join explicitly rejects column-to-column inner predicates.

TPC-H Q4 is now implemented end to end:

- `aigen_join_bench --query q4` builds the Q4 plan: orders date quarter
  `[1993-07-01, 1993-10-01)` (two build predicates), probe predicate
  `l_commitdate < l_receiptdate` (rhs column), COUNT aggregate and carried
  `o_orderpriority` (encoded first-char ASCII like existing Q3 string
  encodings). The harness folds build-keyed groups with `count > 0` by
  carried priority, matching SQL's `EXISTS` outer GROUP BY.
- `scripts/export_tpch.py` exports Q4 orders (`o_orderkey`, `o_orderdate`,
  `o_orderpriority`) and lineitem (`l_orderkey`, `l_commitdate`,
  `l_receiptdate`) sorted by the join key, plus matching parquet columns.
- `scripts/compare_q4.py` runs alternating paired rounds against the exact
  DuckDB Q4 `EXISTS` SQL, checks the five-priority count map against DuckDB,
  verifies kernel groups against the reference, and records source/binary/host
  identity under the same quiet and MAD gates as Q3.
- `scripts/auto_plan.py` accepts `compare_q4` receipts with aligned workers,
  DuckDB answer check and qualified measurement status.

Fresh complete suite under
`docs/receipts/tpch-suite-q4-coverage-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q1 SF1         | 5.842 ms      | 248.011 ms   | 0.023553 | 42.46x  |
| Q1 SF2         | 11.604 ms     | 492.375 ms   | 0.023568 | 42.43x  |
| Q3 full SF1 t1 | 7.382 ms      | 49.601 ms    | 0.148831 | 6.72x   |
| Q3 full SF2 t1 | 15.485 ms     | 99.469 ms    | 0.155675 | 6.42x   |
| Q3 full SF1 t4 | 2.144 ms      | 21.441 ms    | 0.100011 | 10.00x  |
| Q3 full SF2 t4 | 4.305 ms      | 37.820 ms    | 0.113818 | 8.79x   |
| Q4 SF1         | 9.425 ms      | 36.912 ms    | 0.255332 | 3.92x   |
| Q4 SF2         | 18.530 ms     | 71.478 ms    | 0.259241 | 3.86x   |
| Q6 SF1         | 2.887 ms      | 23.950 ms    | 0.120559 | 8.29x   |
| Q6 SF2         | 5.742 ms      | 46.458 ms    | 0.123590 | 8.09x   |

`scripts/auto_plan.py --suite` reports 10 scenarios, 0 unresolved, 10 wins,
geometric mean ratio 0.103742 (9.64x), worst 0.259241, complete queries
`[q1, q3, q4, q6]`, still **bounded-specialized-suite** with

`general_sota=false` (4 of 22). The geomean is lower than the 0100
three-query suite (12.21x) because Q4 is a harder-ratio 3.9x query and adds
two more scenario ratios; every scenario remains an eligible exact win.

## Architecture / Flow

```text
graph: flat
[0102 attribution]
  |-- helper microbench + build-only phase: bfvec faster (-2.0-3.0% build)
  |-- full t4 phase: probe phase slower (+5.2-5.5%)
  |-- JIT asm: regalloc/jump-layout shift, probe IR identical; NOP scan proves layout sensitivity
  '-- verdict: reject/revert build_filter_vec; require end-to-end paired gates
        |
[0102 coverage]
  |-- aigen_predicate.right_column + join layout/io rhs pointers + scalar codegen
  |-- bench --query q4: date range build predicates, l_commitdate < l_receiptdate probe predicate, COUNT + carried priority fold
  |-- export_tpch Q4 datasets + parquet; compare_q4.py DuckDB EXISTS check; auto_plan compare_q4 support
  '-- refreshed 10-scenario suite (Q1/Q3/Q6/Q4) -> complete queries 4/22, bounded-specialized-suite
```

## Extensibility notes

- `right_column` is opt-in per predicate; constant predicates keep their
  existing fast vector/mask paths. When a plan has rhs probe predicates,
  validation rejects `match_mask` so it lowers through the generic scalar
  predicate path; build predicates can still use `build_mask_vec` when all
  build predicates are constant.
- Future single-table range/join predicates (for example Q14/Q19-style
  column-column or two-bound filters) reuse the same layout/io fields and
  scalar lowering without a new plan shape. Multiple constant predicates per
  side were already supported and are now exercised by Q4's two orderdate
  bounds.
- Q4's outer priority fold lives in the harness after the kernel emits dense
  order-keyed groups, so future grouped join queries with a build-side
  dimension column can reuse the carried-column path instead of adding
  per-query codegen.
- The attribution receipts keep both grid JSON and disassembly so future JIT
  codegen changes can compare layout/frame deltas before accepting a
  build-side optimization.

## Code and receipt targets

| Target                                                                     | Change                                                                                                                 |
| -------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------- |
| `include/aigen.h`, `include/aigen_join.h`                                  | `right_column` predicate field; join layout rhs column pointers and io rhs column arrays                               |
| `src/aigen_join.c`                                                         | Resolve/validate rhs columns, reference comparison, reject match_mask/vector-mask combinations and semi rhs predicates |
| `src/aigen_join_codegen.c`                                                 | Scalar rhs column loads and preloaded rhs pointer slots                                                                |
| `src/aigen_join_bench.c`                                                   | `--query q4` plan, answer formatter, rhs io wiring, mask telemetry                                                     |
| `src/aigen_join_grid.c`                                                    | rhs io wiring for semi-aware grid harness                                                                              |
| `scripts/export_tpch.py`                                                   | Q4 orders/lineitem binary and parquet export                                                                           |
| `scripts/compare_q4.py`                                                    | New paired DuckDB Q4 `EXISTS` comparison tool                                                                          |
| `scripts/auto_plan.py`                                                     | Accept and validate `compare_q4` suite receipts                                                                        |
| `tests/test_join.c`, `tests/test_join_kernel.c`, `tests/test_auto_plan.py` | RHS predicate validation/reference/kernel gates (37 sorted cases) and suite tool test                                  |
| `docs/receipts/join-fullq3-build-filter-attribution-2026-12-19/`           | 4-arg io grids, t4 phase-split receipts, baseline/bfvec JIT disassemblies                                              |
| `docs/receipts/tpch-suite-q4-coverage-2026-12-19/`                         | Refreshed 10-scenario suite receipts, manifest and auto-plan                                                           |
| `feedback/0102-build-filter-attribution-q4-coverage.md`                    | This note                                                                                                              |

## Verification gates

- Local and remote `make verify test`: pass (`test_plan` 2 cases,
  `test_join` 3 cases, q6/flow gates).
- Remote `test-filc` (Fil-C 0.686): pass; `check-policy` pass;
  `test-flow-tools`, `test-suite-tools` (12 `test_auto_plan.py` tests),
  `test-q6-tools` pass.
- Remote lane: `make test-lane` pass including `test_join_kernel` 37 cases
  with `AIGEN_GATE_SORTED_MERGE=1` (`sorted_merge_rhs_predicate` and
  `sorted_merge_parallel4_rhs_predicate`); `make test-asan` pass.
- Q4 comparisons: SF1 and SF2 exact against DuckDB priority counts, kernel
  groups match reference, measured receipts eligible/qualified.
- Complete suite: 10 scenarios, 0 unresolved, `matches_tree: true` at source
  digest `faa4110c58ab636f4eac8f58351a5dc7db1ae11423a23f24a5d722dc36cf2a52`,
  10 wins, geomean 0.103742 (9.64x), worst 0.259241, complete queries
  `[q1, q3, q4, q6]`, `general_sota=false`.
- Repository gates: `release-flow` rebuilt, `make lint-docs` pass,
  `python3 scripts/check-public-tree.py` clean; GitHub CI gates run on the
  pull request.

## Decision log

| Observation                                                                                         | Decision                                                                                  |
| --------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Combined helper microbench and build-only phase are faster                                          | Keep the helper idea as micro-evidence only; do not promote from build-only data          |
| Full t4 regression remains with 4-arg io helper; phase split puts slowdown in unchanged probe phase | Reject and revert `build_filter_vec`; attribute to JIT register/block-layout perturbation |
| JIT NOP scan swings both kernels ~90% at bad pads                                                   | Record layout sensitivity lesson and archive disassembly/phase receipts                   |
| `right_column` scalar path admits exact Q4 with existing join engine                                | Add Q4 as fourth complete TPC-H query and accept `compare_q4` in auto-plan                |
| Only 4 of 22 TPC-H queries are complete                                                             | `general_sota` stays false; next coverage target is another join shape (Q12/Q14)          |

## Remaining Unknowns

- The exact microarchitectural penalty split between register spills, branch
  placement and front-end layout inside the giant sorted-merge JIT function is
  not isolated; the phase split and padding scan localize it to probe layout,
  not helper arithmetic.
- Q4 currently has single-thread suite scenarios only; a four-thread Q4 grid
  candidate is future work.
- TPC-H coverage is 4 of 22 (Q1, Q3, Q4, Q6); `general_sota` remains false.
