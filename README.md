# ai-gen

Plan-driven code generation for data-flow kernels, in pure C.

`ai-gen` turns an admitted plan (columns, predicates, DAG expressions, groups
and exact integer reductions) into LLVM IR. [`jitkit`](../jitkit) verifies,
optimizes, emits and maps the module through an auditable C lane; C owns no
hard-coded kernel body. Every measurement is a paired receipt, and
`scripts/auto_plan.py` decides candidates instead of a reviewer or a fixed
heuristic.

## Values

- **Motivation before motion.** Every round starts from an explicit motivation
  and a falsifiable target; behavior points at the motivation, never the reverse.
- **Dynamic orchestration, not a general engine.** JIT specialization follows
  admitted workload and data features across CPU, memory and IO; SQL and
  Parquet read/write are the training ground where that specialization earns
  its keep.
- **Evidence over opinion.** Oracle before timing, paired receipts, predeclared
  margins and visible negative results; rejected candidates stay in `feedback/`.
- **Honest scope.** `general_sota` remains false until the full unmodified
  workload is measured; partial coverage is named `bounded-specialized-suite`.
- **Reproducible identity.** One shared source digest binds code, receipts and
  claims; fail-closed gates reject stale, unquiet or unbound evidence.
- **End-to-end arbitration.** Microbenchmarks inform; full paired end-to-end
  grids decide.

## Architecture

```text
graph: flat
[plan: columns, predicates, DAG, groups, sums, means; Parquet feature probe]
                         |
[admit ranges, overflow, groups and immutable input; six allocator modes]
                         |
[bounded DAG -> LLVM-C module; present groups, vector packing, fused dictionary scan]
                         |
[jitkit: verify -> target -> O3 -> verify -> emit -> object hash -> LLJIT]
                         |
[C oracle, timed query, perf and JSON -> bench -> auto_plan -> compare]
```

## Current multi-scenario TPC-H suite

Physical host: Xeon Platinum 8336C, one pinned quiet core per active thread
(exact affinity is recorded per receipt; this snapshot used quiet cores
0/8/12/24/44/60 across scenarios and quiet 4-core blocks for four-thread Q3),
LLVM 14.0.6, DuckDB 2.0.1; flow uses native target specialization, and the join
kernel's admitted sorted merge compiles for the host target. Q3 aligns ai-gen
workers with DuckDB threads (1 or 4). The suite compares four complete TPC-H query shapes at SF1
and SF2: Q1 (multi-aggregate group-by), Q3 (complete three-table join with the
customer `mktsegment` semi-join), Q4 (two-table join with a column-to-column
predicate and EXISTS priority counts) and Q6 (selective filter with exact
sum/count). Data are AIGFLOW1 compact SoA files exported from TPC-H SF1
(6,001,215 lineitem rows) and SF2 (11,997,996 rows); Q3/Q4 also use encoded
orders and customer tables. Both engines exclude loading, parsing, compilation,
oracle and warmup from query timing; DuckDB SQL dispatch/fetch and ai-gen batch
orchestration are included.

| Query   | Scale | Threads | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup | receipts                                                                       |
| ------- | ----- | ------: | ------------: | -----------: | --------------: | ------: | ------------------------------------------------------------------------------ |
| Q1      | SF1   | 1       | 5.837 ms      | 246.774 ms   | 0.023653        | 42.3x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.646 ms     | 497.832 ms   | 0.023394        | 42.7x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q1-sf2.json`         |
| Q3 full | SF1   | 1       | 8.823 ms      | 50.215 ms    | 0.175708        | 5.69x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q3-full-sf1.json`    |
| Q3 full | SF2   | 1       | 15.310 ms     | 97.975 ms    | 0.156264        | 6.40x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q3-full-sf2.json`    |
| Q3 full | SF1   | 4       | 2.137 ms      | 20.536 ms    | 0.104082        | 9.61x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 4       | 4.286 ms      | 38.229 ms    | 0.112111        | 8.92x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 8.207 ms      | 36.347 ms    | 0.225785        | 4.43x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 16.809 ms     | 72.364 ms    | 0.232290        | 4.30x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q4-sf2.json`         |
| Q6      | SF1   | 1       | 3.173 ms      | 24.051 ms    | 0.131915        | 7.58x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.935 ms      | 46.646 ms    | 0.127226        | 7.86x   | `docs/receipts/tpch-suite-decode-plans-2026-12-20/compare-q6-sf2.json`         |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-decode-plans-2026-12-20/manifest.json`
validates all ten receipts, finds zero unresolved items and a matching source
digest (`f263717888ef02b617af3dd6547c5de586a5baca6c3731f77f00120f10f695da`),
and computes a geometric-mean ratio of 0.104550 (9.56x) with ten wins and worst
case 0.232290. Complete queries are `[q1, q3, q4, q6]`; the verdict is
**bounded-specialized-suite**, not general SOTA (4 of 22 queries).

### Parquet read vertical slice with compiled decode plans

Feedback 0103 added the first pure-C Parquet V1 read slice (Thrift compact
footer/pages, Snappy, PLAIN/dictionary pages, RLE/bit-packed indices), a
feature probe and paired DuckDB `read_parquet` Q6 receipts. Feedback 0105
moved JIT into decode with validated fast Snappy, generated width-specialized
RLE decoders (12/6/4 bits on lineitem) and narrow u8/u16/u32 index batches.
Feedback 0106 compiles admitted high-density Snappy pages in prepare into
fixed-stride op plans (49 plans / 11,956,541 ops SF1; 98 / 23,904,068 SF2)
while timed execution still reads compressed literal bytes, materializes all
output bytes and keeps the checked decoder as admission oracle and fallback:

| Scenario | fused compiled plan | eager compact | DuckDB read_parquet | fused / DuckDB | eager / fused |
| -------- | ------------------: | ------------: | ------------------: | -------------: | ------------: |
| Q6 SF1   | 34.136 ms           | 124.892 ms    | 120.179 ms          | 0.284046       | 3.658637      |
| Q6 SF2   | 66.956 ms           | 248.266 ms    | 223.777 ms          | 0.299210       | 3.707880      |

Both 0106 receipts are quiet-eligible and exact against DuckDB
(`docs/receipts/parquet-decode-plans-io-2026-12-20/`); fused read drops 54%
and 55% versus 0105 (74.253 / 149.308 ms) and about 65% versus 0103
(96.571 / 193.013 ms). Predicate pages are literal-heavy and stay on the fast
literal path; plan eligibility is a page-feature decision (tag density,
literal-length cap, payload width). This slice is plan-driven, not unmodified
SQL text parsing, and does not change the 4-of-22 completeness statement.

### Parquet write vertical slice and IO axis

Feedback 0104 added the pure-C Parquet V1 writer, Snappy compression,
dictionary/plain feature selection, the 5% byte-budget policy in auto-plan and
external DuckDB readback. Feedback 0105/0106 optimize measured write costs
with a 1<<16 `uint16_t` hash table, simple byte match extension, inline
16-byte literal copies, bounded-domain dictionaries, per-column codec policy
and measured `snappy_skip` profiles:

| Scenario | plain snappy          | adaptive snappy       | adaptive mixed turbo  | adaptive raw          | DuckDB COPY             | turbo / DuckDB time | turbo / DuckDB bytes |
| -------- | --------------------: | --------------------: | --------------------: | --------------------: | ----------------------: | ------------------: | -------------------: |
| SF1      | 429.9 ms / 75.991 MB  | 222.8 ms / 51.533 MB  | 157.1 ms / 53.301 MB  | 111.3 ms / 65.017 MB  | 444.089 ms / 51.860 MB  | 0.353219            | 1.027783             |
| SF2      | 867.8 ms / 151.925 MB | 450.4 ms / 103.027 MB | 324.9 ms / 106.565 MB | 228.3 ms / 129.986 MB | 894.689 ms / 103.683 MB | 0.365447            | 1.027797             |

The seven-candidate grid adds `adaptive_mixed` (skip 32), `adaptive_mixed_fast`
(skip 64) and `adaptive_mixed_max` (skip 128); SF1 used 7 paired rounds and SF2
used 3 paired rounds (21 writes) to keep shared-host writeback noise inside the
quiet gate. Auto-plan rejects plain, raw and max under the declared 5% byte
budget (SF1 limit 54.109 MB against 51.533 MB minimum) and carries
`adaptive_mixed_turbo`; both comparison receipts are quiet-eligible and exact
against DuckDB readback (`docs/receipts/parquet-decode-plans-io-2026-12-20/`),
cutting write time 43%/42% versus 0105 while staying 2.8% above DuckDB bytes.
Timed ai-gen starts from preloaded compact columns and includes dictionary
build, per-column codec policy, page encoding, Snappy compression and buffered
file write/close; DuckDB COPY times in-memory scan, encode, compression and
file write; startup, load, probe, warmup and readback verification are excluded
for both.

### Dynamic plan and implementation

There is no universal winner. The generator specializes on admitted plan and
data properties, and the harness measures candidates before selecting them:

| Component            | What is specialized                                                                                                                                                    | Evidence         |
| -------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------- |
| flow accumulators    | direct, masked, packed and vector strategies measured per query and scale; present groups, vector width packing and split reduction                                    | 0055-0062        |
| join admission       | sorted merge for ordered keys with parallel key-range merge; hash fallback selectable by env                                                                           | 0068, 0073, 0074 |
| join masks           | branchless 32-row build mask, match-run/skip-run vector masks, host-native codegen, block-buffered pass aggregation, dense no-clear output protocol                    | 0075, 0077-0085  |
| join runtime filters | dense-domain bitmap for fitting key ranges; granule filter admitted only for narrow/clustered keys; blocked bloom fallback                                             | 0066, 0070, 0071 |
| full three-table Q3  | dense customer `mktsegment` semi-join membership, SIMD semi mask, merge-mask matrix, SSE2 bitset packing, skip-block and prefetch policies                             | 0088-0100, 0102  |
| multi-table shape    | column-to-column predicates, RHS predicate scalar lowering and Q4 EXISTS priority fold                                                                                 | 0102             |
| Parquet read path    | feature probe selects fused dictionary mask JIT or eager compact+flow; admitted fast Snappy, compiled Snappy op plans, width-specialized JIT RLE decoders, narrow scan | 0103, 0105, 0106 |
| Parquet write path   | dictionary/plain grid under 5% byte budget; per-column codec policy, 1<<16 fragment Snappy, skip profiles and bounded-domain dictionaries                              | 0104-0106        |
| input allocator      | default `fread_huge`; `mmap_ro` wins load/startup but loses Q6 query; buddy loses on single large input                                                                | 0060             |

Earlier rounds, rejected candidates and measurements remain in `feedback/`
0001-0106; archived receipts stay under `docs/receipts/`. The multi-table
join-order planner (0072) remains an offline cost model.

## Other engine lines

- **Encoded Q6** (`docs/q6-pipeline.md`, feedback 0054): fused decode, filter
  and exact decimal aggregation in generated IR, native target specialization,
  paired DuckDB 2.0.1 and RAPL package energy receipts.
- **Join kernel** (feedback 0012-0053): partitioned slot table, fused clear,
  order-preserving slot and adaptive policy checked against receipts by
  `scripts/check_policy.py`.

## Measurement and decision contract

- One live lane per visit, alternating paired visits, host quiet gate, exact
  result agreement before timing, zero mapping growth on teardown.
- Receipts carry host, engine configuration, source identity, object hash,
  target and per-sample timings; compile/load/prepare/oracle are recorded
  separately from query execution.
- `scripts/source_identity.py` gives flow, Q6, join and Parquet comparisons one
  shared repository digest; a suite refuses stale source, host/lane mismatch,
  unquiet or ineligible receipts, unbound answers and thread mismatches.
- `scripts/auto_plan.py` owns the predeclared margin, relMAD decisions and
  suite coverage/verdict checks; unresolved or unquiet candidates are retained,
  never promoted by hand.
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
make LLVM_ROOT=/usr/lib/llvm-14 JITKIT_DIR=../jitkit ZIG=zig release
make FILCC=/path/to/filcc test-filc
make PYTHON=python3 test-flow-tools
make PYTHON=python3 test-parquet-tools
make check-policy
make lint-docs MD_LINT=/path/to/md-lint
python3 scripts/check-public-tree.py
```

Parquet Q6 commands:

```sh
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
python3 scripts/auto_plan.py --suite docs/receipts/tpch-suite-decode-plans-2026-12-20/manifest.json \
  --out docs/receipts/tpch-suite-decode-plans-2026-12-20/plan-suite.json
```

Dataset format is documented in [docs/flow-pipeline.md](docs/flow-pipeline.md);
the older join dataset format remains in [docs/dataset-format.md](docs/dataset-format.md).

## Gates

| Gate               | Command                        | What it proves                                                                     |
| ------------------ | ------------------------------ | ---------------------------------------------------------------------------------- |
| C core and loaders | `make test`                    | flow/join/Q6/Parquet plans, exact oracles, malformed input and allocator ownership |
| Fil-C core         | `make test-filc`               | allocator, data/plan and Parquet reader tests pass under Fil-C                     |
| Memory safety      | `make test-asan`               | ASan + UBSan over flow/join/Q6/Parquet kernels, allocator and generated tests      |
| Flow JIT lane      | `make test-lane`               | all ten strategies, mutation replay and 300 randomized generic/native lanes        |
| Flow tools         | `make test-flow-tools`         | auto-plan receipts, unquiet refusal and comparison tool contracts                  |
| Parquet tools      | `make test-parquet-tools`      | two-row-group read, write roundtrip, DuckDB readback and receipt contracts         |
| Suite tools        | `make test-suite-tools`        | Q3 comparison guards and auto-plan suite source/host/coverage/SOTA gates           |
| Join policy        | `make check-policy`            | adaptive join policy matches deciding scale receipts                               |
| Documentation      | `make lint-docs`               | all docs and feedback notes pass md-lint                                           |
| Public tree        | `scripts/check-public-tree.py` | tracked tree contains no private paths or artifacts                                |
| Formal models      | `docs/models/`                 | bounded TLA+/TLC group pipeline and buddy allocator invariants with mutations      |

Historical details of earlier single-table, join, Q6-encoded, Q4 and Parquet
milestones are preserved in `feedback/0001`-`0106` and `docs/receipts/`.
