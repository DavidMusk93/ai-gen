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

## Current flow results

Physical host: Xeon Platinum 8336C, one pinned core (core 16, SMT sibling 80),
LLVM 14.0.6, native target specialization. Data are AIGFLOW1 compact SoA files
exported from TPC-H SF1 (6,001,215 lineitem rows) and SF2 (11,997,996 rows).
Both engines exclude loading, compilation, oracle and warmup from query
timing; DuckDB SQL dispatch/fetch and ai-gen batch orchestration are included.
DuckDB 2.0.1 runs with `threads=1`; ai-gen is single-threaded.

| Query | Scale | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup | receipts                                                          |
| ----- | ----- | ------------: | -----------: | --------------: | ------: | ----------------------------------------------------------------- |
| Q1    | SF1   | 5.812 ms      | 247.521 ms   | 0.023482        | 42.6x   | `docs/receipts/flow-cpu-multipack-2026-12-18/compare-q1-sf1.json` |
| Q1    | SF2   | 11.569 ms     | 490.897 ms   | 0.023568        | 42.4x   | `docs/receipts/flow-cpu-multipack-2026-12-18/compare-q1-sf2.json` |
| Q6    | SF1   | 2.783 ms      | 23.782 ms    | 0.117017        | 8.55x   | `docs/receipts/flow-cpu-multipack-2026-12-18/compare-q6-sf1.json` |
| Q6    | SF2   | 5.681 ms      | 46.021 ms    | 0.123446        | 8.10x   | `docs/receipts/flow-cpu-multipack-2026-12-18/compare-q6-sf2.json` |

The official 21-round grids (`direct,masked,packed,vector`) select `vector` at
all four query/scale combinations. The Q1 ratio improved from about 0.0272 to
0.0257 in feedback 0061 and to 0.0235 after batch-lane multi-pair packing
described below. All reported
comparisons are quiet-host and stability eligible (predeclared 1% margin,
relMAD at most 10%). Ratios are a snapshot of this host and representation,
not a portable claim; DuckDB is general and parallel whereas ai-gen spends
compile/prepare memory to know its schema and group domain.

### Dynamic plan and implementation

There is no universal winner. The generator specializes on admitted plan and
data properties, and the harness measures candidates before selecting them:

| Component            | What is specialized                                                                                                                                                        | Evidence         |
| -------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------- |
| accumulator strategy | direct, masked, packed and vector are measured per query and scale                                                                                                         | 0055, 0057, 0061 |
| present groups       | prepare scans raw group columns; absent groups get no accumulators                                                                                                         | 0059             |
| vector widths        | every pair of sums whose per-lane batch bound fits 32-bit shares a 64-bit lane; product nodes whose admitted bound fits 32-bit use narrow multiply; otherwise exact 64-bit | 0061, 0062       |
| CPU flow             | freeze passthru keeps one merge-masked `vpaddq {%k}`; split low/high halves before horizontal reduction; explicit mask8 and unroll ablations were rejected/unresolved      | 0061, 0062       |
| input allocator      | default `fread_huge`; `mmap_ro` wins load/startup/e2e but loses Q6 query; jparser-style buddy loses on single large input                                                  | 0060             |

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
- `scripts/auto_plan.py` owns the predeclared margin and relMAD decisions.
  Unresolved or unquiet candidates are retained, never promoted by hand.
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
| Join policy        | `make check-policy`            | adaptive join policy matches deciding scale receipts                                  |
| Documentation      | `make lint-docs`               | all docs and feedback notes pass md-lint                                              |
| Public tree        | `scripts/check-public-tree.py` | tracked tree contains no private paths or artifacts                                   |
| Formal models      | `docs/models/`                 | bounded TLA+/TLC group pipeline and buddy allocator invariants with mutations         |

Historical details of the earlier single-table, join and Q6-encoded milestones
are preserved in `feedback/0001`-`0062` and `docs/receipts/`.
