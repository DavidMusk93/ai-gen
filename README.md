# ai-gen

Plan-driven code generation for data-flow kernels, in pure C.

`ai-gen` lowers an admitted plan into LLVM IR through the jitkit C lane. The
plan fixes columns, predicates, DAG expressions, groups and exact integer
reductions; C does not hard-code a query kernel body.

Measurements are bound to paired receipts, and `scripts/auto_plan.py` emits
the next action instead of a reviewer choosing candidates by hand.

## Status

TPC-H **coverage and the declared-suite loop are terminal**: 22 of 22 query
shapes at SF1 and SF2, 46 scenarios, zero unresolved and zero candidate
hypotheses.

The model reports `general-tpch-sota` on the declared encoded suite and
`next_action=terminal`.

The claim stays bounded to the declared encoded-suite gates. Parquet read/write
remain independent vertical slices, and a new measured pattern match reopens
the TPC-H optimization loop.

The native full-chain engine reads the same raw TSV files as DuckDB, runs a
plan-driven relational JIT pipeline and streams the TSV answer.

On all 22 queries at SF1/SF2 it lands at 0.096-0.370x of DuckDB time
(2.71x-10.46x faster) with exact answers and eligible paired receipts.

The timed window includes JIT preparation, raw source parse, relational
execution and sink write.

The legacy hand-written raw TSV fair arm still records Q2/Q20/Q21 at
1.043x-1.292x of DuckDB as a historical external baseline; >1000x is not a
same-input engine speedup.

## Values

- **Motivation before motion.** Start from a falsifiable target; point code
  at that target, not the reverse.
- **Dynamic orchestration.** Specialize per admitted workload and data
  features across CPU, memory and IO instead of searching for one global plan.
- **Evidence over opinion.** Oracle before timing, paired receipts,
  predeclared margins, and visible negative results.
- **Honest scope.** `general_sota` is emitted only when all 22 query shapes
  are complete under the declared suite gates; partial coverage is
  `bounded-specialized-suite`.
- **Reproducible identity.** One source digest binds code, receipts and
  claims; fail-closed gates reject stale or unquiet evidence.
- **End-to-end arbitration.** Microbenchmarks inform; paired end-to-end
  grids decide.

## Architecture

```text
graph: flat
[plan: columns, predicates, DAG, groups, sums, means; Parquet feature probe]
                         |
[validate ranges, overflow, groups and immutable inputs]
                         |
[LLVM-C module: admitted plans, present groups, vector packing, fused scans]
                         |
[jitkit: verify -> target -> O3 -> verify -> emit -> object hash -> LLJIT]
                         |
[oracle -> timed run -> perf/JSON -> bench -> auto_plan -> compare]
```

## Results at a glance

| Line                         | Latest result                                                                               | Evidence                                                                        |
| ---------------------------- | ------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------- |
| TPC-H suite                  | 46 scenarios, 22/22 complete, geomean 0.029528 (33.87x), 46 wins, claim `general-tpch-sota` | [tpch-suite.md](docs/tpch-suite.md)                                             |
| Native full-chain 22 queries | SF1+SF2: 0.096-0.370x DuckDB time (2.71x-10.46x faster), exact, 44/44 eligible              | [native-fullchain.md](docs/native-fullchain.md)                                 |
| Full-chain optimization      | node profiles -> policy -> tiled fusion, fan-out, liveness, join swap -> paired gates       | [fullchain-optimization-framework.md](docs/fullchain-optimization-framework.md) |
| Legacy fair raw arm          | Q2/Q20/Q21 SF1+SF2: 1.043x-1.292x DuckDB time, exact answers, 6/6 eligible                  | [fair-tpch.md](docs/fair-tpch.md)                                               |
| Parquet read Q6              | fused 0.232598 (SF1) / 0.255127 (SF2) of DuckDB; eager compact 4.07x slower                 | [parquet.md](docs/parquet.md)                                                   |
| Parquet write Q6             | JIT 0.277834 (SF1) / 0.282626 (SF2) of DuckDB; 5% byte budget                               | [parquet.md](docs/parquet.md)                                                   |
| Writer reuse A/B             | 1.0454x at both scales, bit-identical output hashes                                         | [parquet.md](docs/parquet.md)                                                   |
| Q6 encoded flow              | fused native scan with paired DuckDB and RAPL receipts                                      | [q6-pipeline.md](docs/q6-pipeline.md)                                           |
| Vortex-style source Q6       | 8K zone blocks + FoR/bitpack mmap source: scan 0.342179x DuckDB, bytes 0.667277x            | [vortex-source.md](docs/vortex-source.md)                                       |
| String search routing        | Data-sampled anchor buffer scan + word kernels; q13 SF1/SF2 0.226909x/0.208987x             | [string-search.md](docs/string-search.md)                                       |
| fidx index test              | Test-only fidx adapter + fixture head-to-head vs legacy signature (no DuckDB comparison)    | [fidx-test.md](docs/fidx-test.md)                                               |

Detailed 46-row timing tables, oracle boundaries and reproduction commands
live in [docs/tpch-suite.md](docs/tpch-suite.md) and
[docs/parquet.md](docs/parquet.md).

Ratios above 1000x (Q2 SF1, Q20, Q21) compare encoded pre-closed inputs with
full standard SQL.

The [native full-chain engine](docs/native-fullchain.md) reads identical raw
TSV files and times source parse, query execution and sink write over all
22 TPC-H queries at SF1/SF2.

Vectorized host conjunctions and narrower string literal compares bring
all 44 receipts to 0.096-0.370x of DuckDB, exact.

Probe-aware join buckets, SSE2 host conjunctions, inline short string group
keys, ordered raw field dispatch and `mem2reg` kernels complete the path.

Generated relational kernels run only `function(mem2reg)` so loop state
stays in SSA without broad JIT preparation.

Host range filters, host filters/projects, ranked radix top-N, tiled
streaming, swapped join probes and lazy payloads complete the pipeline.

Low-selectivity lazy scans add adaptive compact row offsets and single-pass
selected decode across deferred columns.

Same-column numeric or date range predicates and single-leaf int32 comparisons
run on host SSE2 mask loops and skip generated filter kernels.

Sparse-match single fixed-width inner joins use sampled host hash-probe
kernels with width-grouped copies; high-match joins keep generated probes.

The long-cycle loop is documented in
[fullchain-optimization-framework.md](docs/fullchain-optimization-framework.md):
node profiles drive policy decisions and ranked generic hypotheses, then
paired receipts admit or reject them.

The legacy [raw TSV fair arm](docs/fair-tpch.md) stays at 1.043x-1.292x as
historical evidence.

See the [high-ratio audit notes](docs/tpch-suite.md#high-ratio-cases-why-1000x-is-credible).

## How it works

- Plans are admitted only when key order, ranges, overflow and allocator
  mode satisfy the plan contract.
- The join kernel selects sorted merge or hash fallback per case; sparse,
  dense, skip and block paths are chosen from measured facts.
- Flow plans pack present groups and vector accumulators; encoded Q6 and
  Parquet scans use generated decoders and feature kernels.
- `scripts/auto_plan.py` normalizes auto-bench workload/hardware facts,
  checks margin/quiet/source gates and emits `optimize_or_measure`,
  `extend_coverage`, or `terminal`.

| Area                     | Read next                                                                                               |
| ------------------------ | ------------------------------------------------------------------------------------------------------- |
| Flow IR and encoded data | [flow-pipeline.md](docs/flow-pipeline.md), [dataset-format.md](docs/dataset-format.md)                  |
| Native full-chain engine | [native-fullchain.md](docs/native-fullchain.md), `docs/receipts/native-fullchain-rawtables-2026-12-27/` |
| TPC-H suite and receipts | [tpch-suite.md](docs/tpch-suite.md), `docs/receipts/tpch-suite-native-joinstream-2026-12-25/`           |
| Legacy fair raw arm      | [fair-tpch.md](docs/fair-tpch.md), `docs/receipts/fair-input-aligned-2026-12-22/`                       |
| Parquet read/write       | [parquet.md](docs/parquet.md), `docs/receipts/parquet-native-joinstream-2026-12-25/`                    |
| Optimization patterns    | [optimization-patterns.md](docs/optimization-patterns.md), `scripts/optimization_patterns.py`           |
| Optimization advisor     | [optimization-advisor](docs/models/optimization-advisor/README.md), `scripts/optimization_advisor.py`   |
| Vortex-style source      | [vortex-source.md](docs/vortex-source.md), `docs/receipts/vortex-source-2026-12-25/`                    |
| String search            | [string-search.md](docs/string-search.md), [fidx-test.md](docs/fidx-test.md)                            |
| Terminal state           | [terminal-state.md](docs/terminal-state.md)                                                             |
| Formal models            | [models](docs/models/) (admission, Q2/Q16/Q20/Q21 closures, flow allocator)                             |
| Decision history         | [feedback](feedback/README.md) (0001-0241)                                                              |

## Measurement contract

- One live lane per visit, alternating paired visits, quiet-host gate, exact
  oracle agreement before timing, zero mapping growth on teardown.
- Receipts carry host, engine config, source identity, object hash, target
  and per-sample timings; compile/load/prepare are recorded separately.
- `scripts/source_identity.py` gives flow, Q6, join and Parquet comparisons one
  shared repository digest; stale, unquiet, unbound or thread-mismatched
  receipts are rejected.
- Native full-chain receipts for all 22 TPC-H queries include plan
  finalization, JIT preparation, raw source parse, relational pipeline and
  sink in the timed window; raw manifests, per-phase medians and paired
  DuckDB `COPY` results live under
  `docs/receipts/native-fullchain-rawtables-2026-12-27/`.
- Legacy fair receipts bind `fair_source_digest` plus their historical
  repository digest; raw TSV manifests and paired DuckDB `COPY` results live
  under `docs/receipts/fair-input-aligned-2026-12-22/`.
- `scripts/auto_plan.py` owns the predeclared margin, relMAD decisions and
  suite coverage/verdict checks. Unresolved candidates are retained.
- Pattern matches stay hypotheses under `optimization_patterns`; they never
  enter `above_margin_candidates` without paired measurement.
- Coverage-complete receipts with matched regimes and zero candidate
  hypotheses emit `next_action=terminal`; missing model facts keep the
  optimization fallback.
- Formal checks under `docs/models/` are bounded `tla-ts` models with named
  mutations; they do not replace runtime receipts.

## Build

Pure C11; the only non-C dependency is the jitkit lane linking `libLLVM-14`
through the LLVM C API.

```bash
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test
make -C fair clean test
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-lane
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit test-asan
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit ZIG=zig release
make FILCC=/path/to/filcc test-filc
make PYTHON=python3 test-flow-tools
make PYTHON=python3 test-parquet-tools
make check-policy
make lint-docs MD_LINT=/path/to/md-lint
python3 scripts/check-public-tree.py
```

Parquet Q6 commands:

```bash
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit ZIG=zig release-parquet
python3 scripts/compare_parquet_q6.py --parquet .tmp/li_sf1.parquet \
  --binary build/release/aigen_parquet_bench --rounds 11 --core 47 \
  --out .tmp/parquet-sf1.json
python3 scripts/bench_parquet_write.py --input .tmp/li_sf1.flow \
  --binary build/release/aigen_parquet_write_bench --rounds 7 --core 47 \
  --out .tmp/write-grid-sf1.json
python3 scripts/compare_parquet_write.py --input .tmp/li_sf1.flow \
  --source-parquet .tmp/li_sf1.parquet \
  --binary build/release/aigen_parquet_write_bench --rounds 11 --core 47 \
  --out .tmp/compare-parquet-write-sf1.json
```

## Gates

| Gate               | Command                        | What it proves                                                                |
| ------------------ | ------------------------------ | ----------------------------------------------------------------------------- |
| C core and loaders | `make test`                    | flow/join/Q6/Parquet/raw/rel plans, exact oracles, malformed input, ownership |
| Fil-C core         | `make test-filc`               | allocator, data/plan and Parquet reader tests under Fil-C                     |
| Memory safety      | `make test-asan`               | ASan + UBSan over flow/join/Q6/Parquet kernels and generated tests            |
| Flow JIT lane      | `make test-lane`               | flow strategies, mutation replay and generic/native relational kernels        |
| Flow tools         | `make test-flow-tools`         | auto-plan receipts, unquiet refusal and comparison contracts                  |
| Parquet tools      | `make test-parquet-tools`      | two-row-group read, write roundtrip, DuckDB readback and receipts             |
| Suite tools        | `make test-suite-tools`        | Q2-Q22 comparison guards and suite source/host/coverage/SOTA gates            |
| Fair arm           | `make -C fair test`            | raw TSV source/sink fixtures and Q2/Q20/Q21 bench fixtures                    |
| Join policy        | `make check-policy`            | adaptive join policy matches deciding scale receipts                          |
| Documentation      | `make lint-docs`               | listed docs and feedback notes pass md-lint layout and prose density          |
| Public tree        | `scripts/check-public-tree.py` | tracked tree contains no private paths or artifacts                           |
| Formal models      | `docs/models/`                 | bounded TLA+/TLC closure invariants with mutations                            |
