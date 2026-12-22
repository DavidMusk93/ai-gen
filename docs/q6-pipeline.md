# Q6: specialize the encoded data pipeline

This path makes a storage-to-aggregate boundary explicit. The host loads an
immutable input and schedules batches; LLVM-C emits every hot row operation.
jitkit compiles, identifies and tears down one live lane.

The benchmark writes measurements, and `scripts/auto_plan.py` selects the
candidate.

```text
graph: flat
[real Parquet] --> [exact exporter] --> [encoded SoA, 8 bytes/row]
[encoded SoA] --> [staged IR decode] --> [scratch, 24 bytes/row]
[scratch] --> [IR predicates, product, integer reduction]
[encoded SoA] --> [fused IR loads, predicates, product, integer reduction]
[both exact SUM/COUNT] --> [alternating paired grid]
[paired grid] --> [auto-plan, predeclared 1%]
[fusion decision] --> [separate fused generic/native pair]
```

The complete Q6 predicates are shipdate in `[8766,9131)` epoch days,
quantity below24 and discount percent in `[5,7]`. Price is an unsigned32-bit
number of cents.

Revenue atoms are `price_cents * discount_percent`, one ten-thousandth of a
currency unit. Both arms compute SUM and an audit COUNT. They preserve the
same input order and batch boundaries.

The64-byte little-endian header is `<8sIIQ4Q8x>`: magic `AIGQ6V1\0`,
version1, four columns, row count, four offsets and eight reserved zero
bytes.

Columns are date:u16, quantity:u8, discount-percent:u8 and price-cents:u32,
in that order. Each starts on a64-byte boundary. The loader checks canonical
offsets, overflow, exact file length and discount domain.

The exporter rejects NULL, unrepresentable values and every lossy decimal
conversion. Before execution, admission requires
`rows * UINT32_MAX * discount_hi <= UINT64_MAX`.

Scratch contains two u32 and two u64 columns. It is allocated before timing.
Staged decoding writes these arrays; fused execution keeps decoded values in
SSA.

The generic-target pair changes this materialization boundary alone. The
later fused generic/native pair changes CPU target alone. Native target
descriptions are copied from jitkit and archived in full.

On a prepared physical host with LLVM14 and the Python DuckDB/Arrow/NumPy
environment:

```sh
make -C ../jitkit LLVM_ROOT=/usr/lib/llvm-14 build/libjitkit.a
make LLVM_ROOT=/usr/lib/llvm-14 release-q6 ZIG=zig
python scripts/export_q6.py --source .tmp/li_sf1.parquet \
  --out .tmp/q6_sf1.aigen --receipt .tmp/q6_sf1-export.json
python scripts/bench_q6.py --input .tmp/q6_sf1.aigen --pair fusion \
  --binary build/release/aigen_q6_bench --rounds 21 --core 16 \
  --out .tmp/q6-sf1-fusion.json
python scripts/auto_plan.py --receipt .tmp/q6-sf1-fusion.json \
  --out .tmp/q6-sf1-fusion-plan.json
```

Repeat for SF2 and, separately, `--pair native`. Preserve every rejected or
unresolved arm.

A quiet observation requires at least95% idle over200ms for the host
aggregate, selected core and its SMT sibling, before and after.

Each measurement visit compiles, checks the oracle and warms up outside the
timer, then executes once and destroys its lane. Generated object identity
must remain constant across visits; mapping growth must be zero.

`scripts/compare_q6.py` takes a resolved planner output, the same encoded
input and source Parquet. It loads DuckDB outside timing into exact DECIMAL
columns and runs Q6 SUM plus COUNT, threads1.

ai-gen holds one prepared lane while11 pairs alternate. SQL dispatch/fetch
is included for DuckDB; encoded loads and batch orchestration are included
for ai-gen.

This is an in-memory fixed-schema comparison with different representations,
not an end-to-end storage or general SQL benchmark.

The optional perf group covers user cycles and instructions in the execution
region. Unsupported or multiplexed counters remain explicit. No energy claim
is made without measured joules.

The paired comparator reads the selected CPU package's RAPL package and DRAM
domains when available, handles counter wrap and records background/idle
plus IPC energy without subtraction.

Domain medians and stability are reported separately. Compilation cost and
reuse amortization belong beside execution time, not inside it.

The [finite model](models/q6-pipeline/README.md) and real kernel tests check
ordering, selection, complete tails and integer reductions. They do not
prove all LLVM optimizations or ideal pipeline/cache utilization.

Existing Q1 and Q3 contracts remain independent; the older Q6 plan has no
quantity column and must not be presented as the complete query measured
here.
