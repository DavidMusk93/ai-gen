# ai-gen

Plan-driven code generation for data-flow kernels, in pure C.

`ai-gen` turns an admitted plan (columns, predicates, DAG expressions, groups
and exact integer reductions) into LLVM IR. [`jitkit`](../jitkit) verifies,
optimizes, emits and maps the module through an auditable C lane; C owns no
hard-coded kernel body. Every measurement is a paired receipt, and
`scripts/auto_plan.py` decides candidates instead of a reviewer or a fixed
heuristic.

The current [composable flow IR](docs/flow-pipeline.md) runs complete TPC-H Q1
and Q6 from the same bounded unsigned DAG, fixed-domain grouping, exact integer
sums and strict post-aggregation means. It compares against DuckDB 2.0.1 on
complete in-memory tables with threads aligned to one. The [encoded Q6
pipeline](docs/q6-pipeline.md) and the join kernel remain in the same repository
and are recorded in `feedback/` 0012-0054.

## Architecture

```text
graph: flat
[plan: columns, predicates, DAG, groups, sums, means]
                         |
[admit ranges, overflow, groups and immutable input; six allocator modes]
                         |
[bounded DAG -> LLVM-C module; present groups, dynamic vector packing/multiply]
                         |
[jitkit: verify -> target -> O3 -> verify -> emit -> object hash -> LLJIT]
                         |
[C oracle, timed query, perf and JSON -> bench_flow -> auto_plan -> compare_flow]
```

## Current multi-scenario TPC-H suite

Physical host: Xeon Platinum 8336C, one pinned core per active thread (core 16
for single-thread; cores 16-19 for four-thread Q3), LLVM 14.0.6, DuckDB 2.0.1;
flow uses native target specialization while the join kernel compiles for the
generic target. Q3 aligns ai-gen workers with DuckDB threads
(1 or 4). The suite compares three distinct TPC-H query shapes at SF1 and SF2:
Q1 (multi-aggregate group-by), Q3 (two-table join, per-order aggregation and
top-10 answer check, single-thread and four-thread) and Q6 (selective filter
with exact sum/count). Data are AIGFLOW1 compact SoA files exported from TPC-H
SF1 (6,001,215 lineitem rows) and SF2 (11,997,996 rows); Q3 also uses the
encoded orders side. Both engines exclude loading, parsing, compilation, oracle
and warmup from query timing; DuckDB SQL dispatch/fetch and ai-gen batch
orchestration are included.

| Query | Scale | Threads | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup | receipts                                                          |
| ----- | ----- | ------: | ------------: | -----------: | --------------: | ------: | ----------------------------------------------------------------- |
| Q1    | SF1   | 1       | 5.825 ms      | 247.405 ms   | 0.023544        | 42.5x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q1-sf1.json`    |
| Q1    | SF2   | 1       | 11.658 ms     | 494.941 ms   | 0.023554        | 42.5x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q1-sf2.json`    |
| Q3    | SF1   | 1       | 48.518 ms     | 71.836 ms    | 0.675400        | 1.48x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q3-sf1.json`    |
| Q3    | SF2   | 1       | 92.823 ms     | 155.441 ms   | 0.597161        | 1.67x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q3-sf2.json`    |
| Q3    | SF1   | 4       | 24.145 ms     | 31.977 ms    | 0.755064        | 1.32x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q3-sf1-t4.json` |
| Q3    | SF2   | 4       | 50.207 ms     | 58.977 ms    | 0.851300        | 1.17x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q3-sf2-t4.json` |
| Q6    | SF1   | 1       | 2.697 ms      | 23.652 ms    | 0.114011        | 8.77x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q6-sf1.json`    |
| Q6    | SF2   | 1       | 5.703 ms      | 45.921 ms    | 0.124195        | 8.05x   | `docs/receipts/tpch-suite-perf-2026-12-18/compare-q6-sf2.json`    |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-perf-2026-12-18/manifest.json`
validates all eight receipts, finds zero unresolved items and a matching source
digest, and computes a geometric-mean ratio of 0.194351 (5.15x) with eight wins
and worst case 0.851300 (Q3 SF2 four-thread). The verdict is
**bounded-specialized-suite**, not general SOTA: only 3 of 22 TPC-H queries are
represented, Q3 omits the customer mktsegment predicate, ai-gen times the
join/aggregate kernel while DuckDB timing includes SQL grouping/order/limit,
both arms exclude parsing/loading/compilation/oracle/warmup, and the result is
one host with fixed-schema encoded SoA versus exact in-memory DECIMAL tables.
Q3 single-thread uses compact sums/counts (feedback 0064), an adaptive runtime
filter from admitted cardinality/load with the same 0.23 threshold, a blocked
64-bit-word bloom when the filter is on, and hoisted io pointers (feedback
0066). The scalar branchless predicate block was slower at both scales and
remains a rejected candidate; perf analysis and paired grids live under
`docs/receipts/join-perf-2026-12-18/`. Four-thread Q3 uses the adaptive
`shared4_slots_c32_adaptive_hoist` layout with four pinned cores and aligned
ai-gen workers/DuckDB threads; both four-thread suite capacities select the
filter off and hoisted pointers cut 6-7% off the previous arm. The full
limitations and gate reasons live in
`docs/receipts/tpch-suite-perf-2026-12-18/plan-suite.json`, feedback 0063-0066.

The official 21-round flow grids (`direct,masked,packed,vector`) select
`vector` at all four flow query/scale combinations. The Q1 ratio improved from
about 0.0272 to 0.0257 in feedback 0061 and to 0.0235 after the batch-lane
multi-pair packing described below. All reported comparisons are quiet-host
and stability eligible (predeclared 1% margin, relMAD at most 10%). Ratios are
a snapshot of this host and representation, not a portable claim; DuckDB is
general and parallel whereas ai-gen spends compile/prepare memory to know its
schema and group domain.

### Dynamic plan and implementation

There is no universal winner. The generator specializes on admitted plan and
data properties, and the harness measures candidates before selecting them:

| Component            | What is specialized                                                                                                                                                            | Evidence         |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------- |
| accumulator strategy | direct, masked, packed and vector are measured per query and scale                                                                                                             | 0055, 0057, 0061 |
| present groups       | prepare scans raw group columns; absent groups get no accumulators                                                                                                             | 0059             |
| vector widths        | every pair of sums whose per-lane batch bound fits 32-bit shares a 64-bit lane; product nodes whose admitted bound fits 32-bit use narrow multiply; otherwise exact 64-bit     | 0061, 0062       |
| CPU flow             | freeze passthru keeps one merge-masked `vpaddq {%k}`; split low/high halves before horizontal reduction; explicit mask8 and unroll ablations were rejected/unresolved          | 0061, 0062       |
| join layout          | compact sums use the plan aggregate count as stride; 32-bit counts are selected when probe rows fit UINT32_MAX; fused clear rejected on single-thread Q3                       | 0064             |
| join filter/threads  | runtime filter is selected from score = load * reject with threshold 0.23; parallel Q3 carries the grid slot-partition layout and requires workers = DuckDB threads = affinity | 0065             |
| join perf path       | enabled filter uses one aligned blocked-bloom word; immutable io pointers are hoisted at entry; scalar branchless predicate rejected (vectorized mask next)                    | 0066             |
| input allocator      | default `fread_huge`; `mmap_ro` wins load/startup/e2e but loses Q6 query; jparser-style buddy loses on single large input                                                      | 0060             |

The first CPU pipeline round moved Q1 `vector` from 6.705 ms to 6.292 ms at SF1
(-6.16%) and 13.447 ms to 12.586 ms at SF2 (-6.40%) against `vector_base`
(feedback 0061). The second round uses the per-lane 2048-row batch bound to pack
all 32-bit-safe pairs and split-reduces packed halves, moving Q1 from 6.263 ms
to 5.745 ms at SF1 (-8.27%) and 12.614 ms to 11.569 ms at SF2 (-8.29%) against
`vector_singlepack`; Q6 emits the identical object hash and stays in its
memory-bound noise band (feedback 0062). The reusable LLVM pattern
(`jitkit_ir_masked_add`), bounded pass-pipeline override and target feature
query now live in `jitkit` (jitkit feedback 0006).

## Other engine lines

- **Encoded Q6** (`docs/q6-pipeline.md`, feedback 0054): fused decode, filter
  and exact decimal aggregation in generated IR, native target specialization,
  paired DuckDB 2.0.1 and RAPL package energy receipts. Historical edge ratios
  in that note remain bounded by its stated scope.
- **Join kernel** (feedback 0012-0053): partitioned slot table, fused clear,
  order-preserving slot and adaptive policy checked against receipts by
  `scripts/check_policy.py`. It reached 0.377 at SF1 4-owner over threads=4 and
  0.487 at SF2; see `feedback/0053-count-entry-late-stage.md` and the receipts
  under `docs/receipts/` for the exact windows.

## Measurement and decision contract

- One live lane per visit, alternating paired visits, host quiet gate, exact
  result agreement before timing, zero mapping growth on teardown.
- Receipts carry host, engine configuration, source identity, object hash,
  target and per-sample timings; compile/load/prepare/oracle are recorded
  separately from query execution.
- `scripts/source_identity.py` gives flow, Q6 and Q3 comparisons one shared
  repository digest; a suite refuses stale source, host/lane mismatch, unquiet
  or ineligible receipts, unbound Q3 answers and thread mismatches.
- `scripts/auto_plan.py` owns the predeclared margin and relMAD decisions, and
  its additive `--suite` mode checks Q3 worker/DuckDB thread/affinity alignment,
  computes multi-scenario coverage and emits an explicit bounded-versus-general
  SOTA verdict. Unresolved or unquiet candidates are retained, never promoted
  by hand.
- `feedback/` keeps the durable why and rejected candidates with their numbers;
  `docs/receipts/` keeps raw receipts and formal/model evidence.

## Build

Pure C11. The only non-C dependency is the jitkit lane linking `libLLVM-14`
through the LLVM C API.

```bash
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-lane
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-asan
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit ZIG=zig release-flow
make FILCC=/path/to/filcc test-filc
make PYTHON=python3 test-flow-tools
make check-policy
make lint-docs MD_LINT=/path/to/md-lint
python3 scripts/check-public-tree.py
```

Flow commands:

```sh
python3 scripts/export_flow.py --source .tmp/li_sf1.parquet \
  --out .tmp/li_sf1.flow --receipt .tmp/flow/export-sf1.json
python3 scripts/bench_flow.py --input .tmp/li_sf1.flow --query q1 \
  --rounds 21 --core 16 --strategies direct,masked,packed,vector \
  --binary build/release/aigen_flow_bench --out .tmp/flow/grid.json
python3 scripts/auto_plan.py --receipt .tmp/flow/grid.json \
  --out .tmp/flow/plan.json
python3 scripts/compare_flow.py --input .tmp/li_sf1.flow \
  --parquet .tmp/li_sf1.parquet --plan .tmp/flow/plan.json \
  --rounds 11 --core 16 --binary build/release/aigen_flow_bench \
  --out .tmp/flow/compare.json
python3 scripts/auto_plan.py --suite docs/receipts/tpch-suite-perf-2026-12-18/manifest.json \
  --out docs/receipts/tpch-suite-perf-2026-12-18/plan-suite.json
```

Dataset format is documented in [docs/flow-pipeline.md](docs/flow-pipeline.md);
the older join dataset format remains in [docs/dataset-format.md](docs/dataset-format.md).

## Gates

| Gate               | Command                        | What it proves                                                                        |
| ------------------ | ------------------------------ | ------------------------------------------------------------------------------------- |
| C core and loaders | `make test`                    | flow plans, exact C oracle, padded/random plans, loader modes and allocator ownership |
| Fil-C core         | `make test-filc`               | allocator, data/plan modules and their tests pass under Fil-C                         |
| Memory safety      | `make test-asan`               | ASan + UBSan over flow/join/Q6 kernels, allocator and generated tests                 |
| Flow JIT lane      | `make test-lane`               | all ten strategies, mutation replay and 300 randomized generic/native lanes           |
| Flow tools         | `make test-flow-tools`         | auto-plan receipts, unquiet refusal and comparison tool contracts                     |
| Suite tools        | `make test-suite-tools`        | Q3 comparison guards and auto-plan suite source/host/coverage/SOTA gates              |
| Join policy        | `make check-policy`            | adaptive join policy matches deciding scale receipts                                  |
| Documentation      | `make lint-docs`               | all docs and feedback notes pass md-lint                                              |
| Public tree        | `scripts/check-public-tree.py` | tracked tree contains no private paths or artifacts                                   |
| Formal models      | `docs/models/`                 | bounded TLA+/TLC group pipeline and buddy allocator invariants with mutations         |

Historical details of the earlier single-table, join and Q6-encoded milestones
are preserved in `feedback/0001`-`0066` and `docs/receipts/`.
