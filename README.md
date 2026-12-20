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
32/44/48/52/56/60 across scenarios and quiet 4-core blocks for four-thread Q3),
LLVM 14.0.6, DuckDB 2.0.1; flow uses native target specialization, and the join
kernel's admitted sorted merge compiles for the host target. Q3 aligns ai-gen
workers with DuckDB threads (1 or 4). The suite compares five complete TPC-H query shapes at SF1
and SF2: Q1 (multi-aggregate group-by), Q3 (complete three-table join with the
customer `mktsegment` semi-join), Q4 (two-table join with a column-to-column
predicate and EXISTS priority counts), Q6 (selective filter with exact
sum/count) and Q14 (flow total scan by PK/FK join elimination plus one
PROMO-filtered join pass with exact scale-10000 revenue atoms). Data are AIGFLOW1 compact SoA files exported from
TPC-H SF1 (6,001,215 lineitem rows) and SF2 (11,997,996 rows); Q3/Q4 and Q14
also use encoded orders/customer or part tables. Both engines exclude loading,
parsing, compilation, oracle and warmup from query timing; DuckDB SQL
dispatch/fetch and ai-gen batch orchestration are included.

| Query   | Scale | Threads | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup | receipts                                                                      |
| ------- | ----- | ------: | ------------: | -----------: | --------------: | ------: | ----------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.827 ms      | 247.418 ms   | 0.023552        | 42.5x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.614 ms     | 490.516 ms   | 0.023677        | 42.2x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q1-sf2.json`         |
| Q3 full | SF1   | 1       | 8.805 ms      | 49.287 ms    | 0.178640        | 5.60x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q3-full-sf1.json`    |
| Q3 full | SF2   | 1       | 17.509 ms     | 97.949 ms    | 0.178759        | 5.59x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q3-full-sf2.json`    |
| Q3 full | SF1   | 4       | 2.545 ms      | 22.699 ms    | 0.112119        | 8.92x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 4       | 4.982 ms      | 37.602 ms    | 0.132499        | 7.55x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 6.280 ms      | 37.196 ms    | 0.168846        | 5.92x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 12.906 ms     | 71.604 ms    | 0.180246        | 5.55x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q4-sf2.json`         |
| Q6      | SF1   | 1       | 2.980 ms      | 23.906 ms    | 0.124639        | 8.02x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.900 ms      | 46.636 ms    | 0.126519        | 7.90x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q6-sf2.json`         |
| Q14     | SF1   | 1       | 8.361 ms      | 35.756 ms    | 0.233842        | 4.28x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 17.245 ms     | 73.906 ms    | 0.233333        | 4.29x   | `docs/receipts/tpch-suite-selectivity-2026-12-20/compare-q14-sf2.json`        |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-selectivity-2026-12-20/manifest.json`
validates all twelve receipts, finds zero unresolved items and a matching source
digest (`c4e09625b14f45765da3ba6d8cc245f31ca72b5dde5c9f8ccdc0b95a1f03016a`),
and computes a geometric-mean ratio of 0.117502 (8.51x) with twelve wins and
worst case 0.233842. Complete queries are `[q1, q3, q4, q6, q14]`; the verdict
is **bounded-specialized-suite**, not general SOTA (5 of 22 queries).

### Parquet read vertical slice with compiled decode plans

Feedback 0103 added the first pure-C Parquet V1 read slice (Thrift compact
footer/pages, Snappy, PLAIN/dictionary pages, RLE/bit-packed indices), a
feature probe and paired DuckDB `read_parquet` Q6 receipts. Feedback 0105
moved JIT into decode with validated fast Snappy, generated width-specialized
RLE decoders (12/6/4 bits on lineitem) and narrow u8/u16/u32 index batches.
Feedback 0106 compiles admitted high-density Snappy pages in prepare into
fixed-stride op plans (49 plans / 11,956,541 ops SF1; 98 / 23,904,068 SF2).
Feedback 0109 moves predicate mapping into the generated width decoders
(`parquet_decode_c*_w*_map`): dictionary masks and discount weights become
feature maps, timed decode emits three sequential byte arrays, and the new
feature-only JIT scan removes the per-row index-to-mask dependency chain while
still materializing all price bytes and keeping the checked decoder as
admission oracle and fallback:

| Scenario | fused mapped feature scan | eager compact | DuckDB read_parquet | fused / DuckDB | eager / fused |
| -------- | ------------------------: | ------------: | ------------------: | -------------: | ------------: |
| Q6 SF1   | 28.482 ms                 | 127.658 ms    | 121.553 ms          | 0.234318       | 4.4820        |
| Q6 SF2   | 56.730 ms                 | 253.954 ms    | 223.394 ms          | 0.253946       | 4.4765        |

Both 0113 refresh receipts are quiet-eligible and exact against DuckDB
(`docs/receipts/parquet-selectivity-refresh-2026-12-20/`). Predicate pages are
literal-heavy and stay on the fast literal path; plan eligibility is a
page-feature decision (tag density, literal-length cap, payload width).
Selective price materialization (dependency closure 117-183 ms vs 15.1 ms full
plan), 8-byte short-op copy (34.3-36.9 ms) and exact plan copies (17.8 vs
15.2 ms) were measured and reverted (feedback 0108/0109). This slice is
plan-driven, not unmodified SQL text parsing, and does not change the 5-of-22
completeness statement.

### Parquet write vertical slice and IO axis

Feedback 0104 added the pure-C Parquet V1 writer, Snappy compression,
dictionary/plain feature selection, the 5% byte-budget policy in auto-plan and
external DuckDB readback. Feedback 0105/0106 added the 1<<16 `uint16_t` hash
table, simple byte match extension, inline literal copies, bounded-domain
dictionaries, per-column codec policy and measured `snappy_skip` profiles.
Feedback 0107 added a native JIT write encode lane (width-specialized bitpack
1..32 and plain `uint32 -> double` conversion) behind a pure-C encoder
interface with scalar fallback. Feedback 0108 removes the u32 key staging
buffer, passes compact typed columns directly into typed dictionary/plain
builders, and adds typed JIT plain kernels for u8/u16 sources (`u16->i32`,
`u8->double` at both scales); scalar and JIT files remain bit-identical.
Feedback 0109 refreshed write receipts after all table-reuse/stamp/smaller/
sparse-clear Snappy profiles lost to the sequential 128 KiB clear; 0113
refreshes the same behavior at the selectivity digest:

| Scenario | plain snappy          | adaptive snappy       | mixed turbo JIT       | mixed turbo scalar    | adaptive raw          | DuckDB COPY             | JIT / DuckDB time | bytes ratio |
| -------- | --------------------: | --------------------: | --------------------: | --------------------: | --------------------: | ----------------------: | ----------------: | ----------: |
| SF1      | 406.4 ms / 75.991 MB  | 197.9 ms / 51.533 MB  | 122.8 ms / 53.301 MB  | 138.9 ms / 53.301 MB  | 73.3 ms / 65.017 MB   | 446.109 ms / 51.860 MB  | 0.275274          | 1.027783    |
| SF2      | 821.2 ms / 151.925 MB | 381.3 ms / 103.027 MB | 249.1 ms / 106.565 MB | 283.2 ms / 106.565 MB | 158.0 ms / 129.986 MB | 906.188 ms / 103.683 MB | 0.274846          | 1.027797    |

The eight-candidate grid also keeps `adaptive_mixed` (skip 32),
`adaptive_mixed_fast` (skip 64) and `adaptive_mixed_max` (skip 128). Both
scales used 3 paired rounds (24 candidate writes) to keep shared-host writeback
inside the whole-host quiet gate. Auto-plan rejects plain, raw and max under
the declared 5% byte budget (SF1 limit 54.109 MB against 51.533 MB minimum)
and carries `adaptive_mixed_turbo`; both 0113 comparison receipts are
quiet-eligible and exact against DuckDB readback
(`docs/receipts/parquet-selectivity-refresh-2026-12-20/`). Grid JIT turbo is
12.0%/12.1% faster than scalar at identical bytes while staying 2.8% above
DuckDB bytes inside the budget. Timed ai-gen starts from preloaded compact
columns and includes dictionary build, per-column codec policy,
width-specialized native/scalar page encoding, Snappy compression and buffered
file write/close; JIT compile, probe, startup, load, warmup and readback
verification are excluded, and DuckDB COPY times in-memory scan, encode,
compression and file write.

### Dynamic plan and implementation

There is no universal winner. The generator specializes on admitted plan and
data properties, and the harness measures candidates before selecting them:

| Component            | What is specialized                                                                                                                                             | Evidence         |
| -------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------- |
| flow accumulators    | direct, masked, packed and vector strategies measured per query and scale; present groups, vector width packing and split reduction                             | 0055-0062        |
| join admission       | sorted merge for ordered keys with parallel key-range merge; hash fallback selectable by env                                                                    | 0068, 0073, 0074 |
| join masks           | branchless 32-row build mask, match-run/skip-run vector masks, host-native codegen, block-buffered pass aggregation, dense no-clear output protocol             | 0075, 0077-0085  |
| join runtime filters | dense-domain bitmap for fitting key ranges; granule filter admitted only for narrow/clustered keys; blocked bloom fallback                                      | 0066, 0070, 0071 |
| full three-table Q3  | dense customer `mktsegment` semi-join membership, SIMD semi mask, merge-mask matrix, SSE2 bitset packing, skip-block and prefetch policies                      | 0088-0100, 0102  |
| multi-table shape    | column-to-column predicates, RHS predicate scalar lowering and Q4 EXISTS priority fold                                                                          | 0102             |
| Parquet read path    | feature probe selects fused dictionary mask JIT or eager compact+flow; admitted fast Snappy, compiled op plans, mapped JIT RLE feature decoders, feature scan   | 0103-0106, 0109  |
| Parquet write path   | dictionary/plain grid under 5% byte budget; per-column codec policy, 1<<16 fragment Snappy, skip profiles, typed direct-source dictionaries and JIT encode lane | 0104-0108        |
| input allocator      | default `fread_huge`; `mmap_ro` wins load/startup but loses Q6 query; buddy loses on single large input                                                         | 0060             |

Earlier rounds, rejected candidates and measurements remain in `feedback/`
0001-0113; archived receipts stay under `docs/receipts/`. The multi-table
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
python3 scripts/auto_plan.py --suite docs/receipts/tpch-suite-selectivity-2026-12-20/manifest.json \
  --out docs/receipts/tpch-suite-selectivity-2026-12-20/plan-suite.json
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

Historical details of earlier single-table, join, Q6-encoded, Q4, Q14 and Parquet
milestones are preserved in `feedback/0001`-`0113` and `docs/receipts/`.
