# Bounded composable flow IR

`aigen_flow` emits row decoding, predicates, a typed unsigned expression
DAG, fixed-domain grouping, multiple exact reductions and strict
post-aggregation means through LLVM C and the existing jitkit lane.

Query formulas live in declarative plans; `aigen_flow_codegen.c` has no
query-specific branch. Q1, Q6 and a custom addition DAG exercise the same
API. Existing APIs remain independent.

```text
[immutable AIGFLOW1 SoA] -> [actual ranges + overflow admission]
                                         |
                              [declarative expression DAG]
                                         |
                             [LLVM C -> jitkit native lane]
                                         |
                      [decode/filter/group/sums in one row loop]
                                         |
                       [strict means after complete input]
```

The API has24 topologically ordered CONST/COLUMN/ADD/SUB/MUL nodes, eight
sums, eight groups, two mixed-radix group columns, eight predicates and four
means.

Unsigned subtraction requires nonnegative interval bounds; arithmetic and
whole-input reductions must fit u64. The loader scans immutable real input
ranges before admission.

Callers constructing in-memory data must call `aigen_flow_measure` and
retain the admitted data/plan unchanged while the lane is used. The
scheduler supplies complete2048-row batches including partial tails.

All hot row arithmetic is IR; Python exports and measures only.

The AIGFLOW1 little-endian header is128 bytes, encoded by `<8sIIQ8Q40x>`:
magic, version1, seven columns, row count, eight offsets (the last zero),
and 40 reserved zero bytes.

Each column starts at a canonical64-byte offset; the loader requires exact
file size, domains, zero reserved bytes and a little-endian host, and owns a
selectable input allocation (`fread64`, `mmap_ro`, `staging64`,

`fread_huge`, `staging_huge` or `buddy`; default `fread_huge`). The exporter
rejects NULL, unknown flags and lossy decimal reconstruction and preserves
source order.

| Column        | Encoding       | Domain       |
| ------------- | -------------- | ------------ |
| shipdate      | u16 epoch days | 0–65535      |
| quantity      | u8             | 0–255        |
| discount      | u8 percent     | 0–100        |
| extendedprice | u32 cents      | 0–4294967295 |
| tax           | u8 percent     | 0–100        |
| returnflag    | u8 index       | A/N/R→0/1/2  |
| linestatus    | u8 index       | F/O→0/1      |

The payload is11 bytes per row. Q1 selects shipdate≤10471 (1998-09-02),
groups by `returnflag*2+linestatus`, and returns six integer reductions:
quantity, base price, discounted price, charge, discount and count.

Their scales are 1,100,10000,1000000,100,1. Three means use quantity, base
price and discount sums/count.

Q6 selects shipdate in `[8766,9131)`, quantity<24 and discount in `[5,7]`
percent, uses one group and returns `SUM(extendedprice*discount)` in
10000-scale atoms plus COUNT, with no means.

C and generated IR use the same strict two-division f64 ordering; empty
groups have zero means and are absent from the SQL result.

DuckDB emits DOUBLE averages; the external comparator checks exact integer
sums/counts and predeclares relative/absolute AVG bounds of 1e-12, recording
observed deltas.

Direct indexing, masked per-group PHIs, packed vector lanes and vector row
lanes differ only in accumulator strategy. All use native targeting, the
same plans, source order, predicates, expressions and scheduling.

Packed splits each group's eight sum lanes into power-of-two vector chunks
(4+2 for Q1), builds atoms, applies one vector predicate mask, and performs
one load/add/store per chunk; unused lanes remain zero.

On this host jitkit's native `default<O3>` SLP-vectorizes scalar direct IR
into the same 4+2 object as a scalar-select packed variant, so the explicit
packed candidate instead uses a branchless vector mask to reduce

instructions per row.

The vector strategy treats each 2048-row scheduler batch as a cache tile and
processes eight rows per AVX512 vector.

During prepare, it scans the immutable admitted raw group columns to find
groups that actually occur; absent groups receive no accumulators (the
one-pass scan cost is part of startup wall and compile preparation, not

query execution).

It computes predicates, group indices and DAG atoms as `<8 x i64>` vectors,
keeps present-group×sum accumulators in zmm registers across the batch
(split into sum chunks sized to stay within32 zmm), and reduces each

accumulator's eight row lanes into the exact scalar sum once per batch.
Loads are `vpmovzx*` memory-to-vector extensions; full vectors use8-row
strides and a scalar remainder loop handles partial batches.

The default `vector` implementation is dynamic with respect to admitted plan
and data bounds.

For a 2048-row batch each of the eight row lanes accumulates at most 256
rows, so a sum with `max_per_row * 256 <= UINT32_MAX` is safe in a 32-bit
half.

The generator greedily packs every fitting sum pair into one 64-bit lane
accumulator (preferring a constant high half), and if a multiply node's
admitted range fits `UINT32_MAX`, it multiplies in 32-bit lanes and

widens the exact result. Because the low halves can exceed `UINT32_MAX`
across the eight lanes, packed accumulators are split into low and high
`<8 x i64>` vectors before horizontal reduction.

Q1 packs `count` with `quantity` and `base price` with `discount`, cutting
20 masked adds per 8 rows to 16, and narrows `price * (100 - discount)`;
paired medians fall another 8.27% at SF1 and 8.29% at SF2 against

`vector_singlepack`. Q6 emits the same object hash as `vector_singlepack`
and stays in its memory-bound noise band.

Explicit ablation strategies `vector_base`, `vector_pack`,
`vector_singlepack`, `vector_mask8`, `vector_unroll` and `vector_mul32`
remain selectable and measured; byte-lane masks were slower, manual

four-vector unrolling was unresolved/slower on Q6, and narrow multiply alone
was a smaller gain than the combined dynamic implementation.

None of these rules depend on the query name; they are derived from the
admitted DAG, ranges, present groups and batch contract.

The accumulator select uses jitkit's `jitkit_ir_masked_add` freeze passthru
so O3 InstCombine cannot rewrite `select(mask, acc+atom, acc)` into
`acc + select(mask, atom, 0)`; the backend emits a single merge-masked

`vpaddq {%k}` instead of a masked zeroing move plus scalar add. The grid
records 21 alternating pairs with one live lane per visit.

It records compile, complete C startup, preparation, oracle and input load
wall times separately from execution. User-region perf uses enabled/running
deltas and rejects multiplexed counters.

Grid candidates never choose themselves; `auto_plan.py` owns the1% margin
and relMAD≤10% decision. An unquiet host yields an unresolved plan. Rejected
candidates retain their samples and object identity.

```sh
make LLVM_ROOT=/usr/lib/llvm-14 test-lane
make LLVM_ROOT=/usr/lib/llvm-14 release-flow ZIG=zig
python3 scripts/export_flow.py --source .tmp/li_sf1.parquet \
  --out .tmp/li_sf1.flow --receipt .tmp/flow/export-sf1.json
python3 scripts/bench_flow.py --input .tmp/li_sf1.flow --query q1 \
  --rounds 21 --core 16 --strategies direct,packed,vector \
  --out .tmp/flow/grid-sf1.json
python3 scripts/auto_plan.py --receipt .tmp/flow/grid-sf1.json \
  --out .tmp/flow/plan-sf1.json
python3 scripts/compare_flow.py --input .tmp/li_sf1.flow \
  --parquet .tmp/li_sf1.parquet --plan .tmp/flow/plan-sf1.json \
  --rounds 11 --core 16 --out .tmp/flow/compare-sf1.json
python3 scripts/bench_flow_alloc.py --input .tmp/li_sf1.flow --query q6 \
  --strategy vector --rounds 21 --core 16 --out .tmp/flow/alloc-sf1.json
python3 scripts/auto_plan.py --receipt .tmp/flow/alloc-sf1.json \
  --out .tmp/flow/plan-alloc-sf1.json
```

The comparison runs complete in-memory DuckDB Q1 or Q6 with exact DECIMAL
price, discount and tax, threads1 on the same core; the plan's `q1_flow` or
`q6_flow` prefix selects the SQL and exactness comparator.

Parsing, loading, compilation, oracle and warmup are excluded from both
execution timings. DuckDB SQL dispatch and fetch remain included.

The flow loader validates a regular AIGFLOW1 file through a regular file
size/header check and exposes six ownership modes.

The default `fread_huge` reads the validated file directly into a
2MiB-aligned arena with `MADV_HUGEPAGE`; `mmap_ro` keeps one read-only
mapping with a documented immutable-file contract; `staging64` and

`staging_huge` validate a read-only mapping and copy into the destination;
`buddy` uses a single-arena power-of-two allocator with 64-byte leaves,
free-list splitting/coalescing and generation-checked leases; `fread64`

is the original aligned baseline. Every mode checks canonical offsets, zero
reserved bytes, exact file size, domains and ranges before use.

The paired allocator grid measures load, startup, query and load-plus-query
end-to-end separately; `auto_plan.py` decides each metric.

On this host `mmap_ro` wins load/startup/ end-to-end by 24-26%, while
default `fread_huge` wins Q6 query over non-hugepage allocations and keeps
lower peak RSS than staging; Q1 hugepage query differences remain below

the 1% margin. RAPL package/DRAM domains are separate observations including
background, idle and ai-gen IPC; they are neither task-only energy nor
additive totals.

Quiet and stability gates apply independently to energy.

Q1 and Q6 grids are decided per plan: vector wins both plans at both scales
after present-group specialization, and direct/packed/masked remain
independently measured candidates.

The finite [group model](models/group-pipeline/README.md) and
[buddy allocator model](models/flow-alloc/README.md) precede their
implementation claims.

DropTail, AliasStride, DropMask, MisplaceLane, DropVectorTail,
DropVectorMask, MisplaceVectorLane and SkipPresentGroup mutants fail the
intended invariants.

Kernel tests replay selected tails at2049/4097 (and a length5 input with an
absolutely absent group) and mutate the named actual LLVM group-stride,
packed-lane and vector-mask operands before compilation.

A deterministic property gate generates15 valid random plans over
batch-boundary row counts (0 through4097) and checks all300 native/generic
lanes across all ten implementations (direct, masked, packed, vector,

vector_base, vector_pack, vector_mask8, vector_unroll, vector_mul32,
vector_singlepack) against the C oracle. Model/source alignment is a
separate acceptance gate, not an unbounded proof of generated code.

Pure C, Fil-C, Zig, ASAN/UBSAN, lane, existing join/policy and external
tooling gates cover the implementation.

The found reusable IR pattern (`freeze` passthru masked add), bounded
pass-pipeline override and target feature query are shipped in jitkit rather
than private to this generator.
