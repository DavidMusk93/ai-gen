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
flow uses native target specialization, and the join kernel's admitted
sorted-merge path compiles for the host target with a generic fallback. Q3
aligns ai-gen workers with DuckDB threads
(1 or 4). The suite compares three distinct TPC-H query shapes at SF1 and SF2:
Q1 (multi-aggregate group-by), Q3 (complete three-table join with the customer
`mktsegment` semi-join at single-thread and four-thread, per-order aggregation
and top-10 answer check) and Q6 (selective filter with exact sum/count). Data
are AIGFLOW1 compact SoA files exported from TPC-H SF1 (6,001,215 lineitem
rows) and SF2 (11,997,996 rows); Q3 also uses the encoded orders side with
`o_custkey` and the encoded customer table. Both engines exclude loading,
parsing, compilation, oracle and warmup from query timing; DuckDB SQL
dispatch/fetch and ai-gen batch orchestration are included.

| Query   | Scale | Threads | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup | receipts                                                                           |
| ------- | ----- | ------: | ------------: | -----------: | --------------: | ------: | ---------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.828 ms      | 246.659 ms   | 0.023628        | 42.3x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.614 ms     | 493.699 ms   | 0.023524        | 42.5x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q1-sf2.json`         |
| Q3 full | SF1   | 1       | 10.349 ms     | 50.616 ms    | 0.204468        | 4.89x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q3-full-sf1.json`    |
| Q3 full | SF2   | 1       | 21.436 ms     | 98.292 ms    | 0.218081        | 4.59x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q3-full-sf2.json`    |
| Q3 full | SF1   | 4       | 2.787 ms      | 21.457 ms    | 0.129889        | 7.70x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 4       | 5.664 ms      | 38.734 ms    | 0.146229        | 6.84x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q3-full-sf2-t4.json` |
| Q6      | SF1   | 1       | 2.972 ms      | 23.896 ms    | 0.124367        | 8.04x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.702 ms      | 46.963 ms    | 0.121406        | 8.24x   | `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/compare-q6-sf2.json`         |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/manifest.json`
validates all eight receipts, finds zero unresolved items and a matching source
digest, and computes a geometric-mean ratio of 0.095822 (10.44x) with eight wins
and worst case 0.218081 (Q3 full SF2 single-thread). All three represented
queries are complete (`complete_tpch_queries = [q1, q3, q6]`) with Q3 measured
as a full three-table join at single-thread and four-thread for both scales.
The full-Q3 strategy sweep (feedback 0092) selects buildmaskfast over the
two-table blockpass pipeline; the straight-line 32-lane semi mask selects its
vector variant (feedback 0093); the merge-mask matrix adds match_mask to
single-thread full Q3 while parallel4 stays unmasked (feedback 0095); SSE2
direct bitset packing cuts the semi rebuild 5-9x (feedback 0096). Full Q3 now
selects buildmaskfast_vec+match_mask at t1 and parallel4_buildmaskfast_vec at
t4, while two-table Q3 keeps its blockpass promotion. The verdict is still
**bounded-specialized-suite**, not general SOTA: only 3 of 22 TPC-H queries are
represented, ai-gen times the semi-join phase plus join/aggregate kernel while
DuckDB timing includes SQL grouping/order/limit, both arms exclude
parsing/loading/compilation/oracle/warmup, and the result is one host with
fixed-schema encoded SoA versus exact in-memory DECIMAL tables. Earlier
complete-Q3 and two-table Q3 receipts remain archived in
`docs/receipts/tpch-suite-fullq3-semi-seq-2026-12-19/`,
`docs/receipts/tpch-suite-fullq3-semi-pack-2026-12-19/`,
`docs/receipts/tpch-suite-fullq3-complete-2026-12-19/` and
`docs/receipts/tpch-suite-fullq3-2026-12-19/`.
Q3 single-thread admits sorted merge when validation proves the build key is
strictly increasing, the probe key is non-decreasing and passing build rows fit
capacity (feedback 0068); the bench tries `merge_clean` with `build_mask`,
bounds-free `build_mask_fast`, 8-lane `match_mask`, 8-lane or 16-lane `skip_mask`,
host `native_target`, `fused_skip_match`, `build_mask_vec` and `block_pass_buffer` admission first (nonzero build keys,
no key-zero branch, no dead carried zero stores, branchless 32-row build mask
lowered as a full-block vector compare plus scalar tail, explicit `<8 x i32>`
equality/predicate masks with set-bit accumulation and branchless run-length
advance, explicit `<8 x i32>` or 16-lane skip-run less-than masks with ctz
advance, host CPU/features from `jitkit_target_host`, and reuse of the 16-lane
skip key vector for match equality bits with a full 8-lane fallback when a run
crosses the block or reaches 8 lanes; paired feedback 0074-0075,
0077-0080, 0082-0084) with plain sorted-merge fallback; non-i32 probe predicates fall
back without `match_mask`, and the hash fallback remains selectable with
`AIGEN_JOIN_HASH=1`. Probe predicate row compaction was rejected after a +13.8%
smoke regression because sorted merge already evaluates the probe predicate
only on matching keys and conditional joined rows are far sparser than the
global predicate pass rate (feedback 0076). The sorted gate reset bug was fixed
so all clean, build-mask, match-mask, skip-mask, native, wide-skip, fused and
fused-vector-build-mask cases execute sorted merge, and long match and skip runs exercise the `0xFF`
and 16-lane fallback paths (feedback 0078-0080, 0082-0084). Four-thread Q3 uses
key-range parallel sorted merge: each worker owns a contiguous raw build-row
window, binary-searches its probe key range on the sorted probe column, and
writes its dense groups into a disjoint table slice with fast build-mask,
match-run and 16-lane skip-run compaction compiled for the host target
(`sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist`,
feedback 0073/0075/0077-0081). Paired t4 grids moved the sorted-merge arm from
22.190 to 10.185 ms at SF1 and 46.173 to 20.377 ms at SF2 (feedback 0073), then
to 9.736 and 19.537 ms after the first build-mask compaction (-4.61%/-3.51% vs
the previous parallel champion; feedback 0075), then to 9.587 and 19.164 ms with
bounds-free lowering (-1.07%/-2.07%; feedback 0077), then to 8.987 and 18.275
ms with match-run masks (-4.67%/-5.14%; feedback 0078), then to 8.842 and
17.754 ms with skip-run masks (-1.01%/-1.47%; feedback 0079), then to 8.150 and
16.209 ms with host-native target codegen (-8.26%/-8.76%; feedback 0080), then
to 7.912 and 15.803 ms with 16-lane skip-run masks (-1.60%/-2.23%; feedback
0081). Single-thread paired grids then moved the SF1/SF2 arm from 17.549/39.140
ms with fused skip/match key reuse to 16.562/37.389 ms (-5.62%/-4.47%; feedback
0082); the fused parallel4 arm's 0.88%/0.56% t4 lead is below the predeclared
1% margin, so auto_plan keeps the wide-skip t4 arm. Vectorizing the 32-row
build mask to two 16-lane i32 compares then wins -2.00%/-1.76% at t1 and
-3.88%/-3.21% at t4 over the fused arm (4/4 grids resolved; feedback 0083),
and cuts object size 4800 to 4040 bytes. Block-buffered pass aggregation with
aggregate-column prefetch then cuts LLC load misses 83.2% and wins a further
-6.58%/-6.10% at t1 and -5.21%/-5.23% at t4 over fused+vec (4/4 grids
resolved; feedback 0084). A first-principles attribution then found that the
timed grid and bench loops charged every dense sorted-merge arm a
single-threaded capacity-wide output clear (about 48 MB and half of the SF1 t4
sample at 2M capacity) even though dense merge overwrites its written
`[0, groups_seen)` prefix and never reads prior output. Storing per-partition
`groups_seen`, garbage-prefilling before exactness and skipping capacity clear
for dense arms drops Q3 t1/t4 to 13.386/3.493 ms at SF1 and 27.053/6.989 ms at
SF2 (4/4 grids resolved, blockpass carried with 6.77%-9.92% leads), and raises
the suite geometric mean to 0.087523 (11.43x), eight wins, zero unresolved,
worst 0.189340 (feedback 0085). This supersedes the 256-bucket two-level hash t4
arm (feedback 0069), which remains
as a measured fallback/candidate for unordered inputs. Runtime
filter experiments add a dense-domain bitmap candidate that wins -12% vs
blocked bloom when the key range fits the filter bits (feedback 0070) and a
256-row granule filter that is rejected on broad Q3 keys (+10.2%) but wins
-71.3% on clustered keys (feedback 0071). The multi-table join-order planner
(feedback 0072) remains an offline cost model with Q3/Q5/Q10 estimates.
Full three-table Q3 execution rebuilds an exact dense customer
`mktsegment` semi-join membership set per round and tests `orders.o_custkey`
inside the sorted-merge build mask (feedback 0088); the semi-aware grid carries
the timed phase through parallel candidates (feedback 0089). The semi
membership rebuild stages branchless predicate bytes, packs them into the
bitset with SWAR groups (feedback 0090), and uses the full inner key domain
with sequential direct-index staging to drop the per-row range check
(feedback 0091). The full-Q3 strategy sweep selects build-mask-fast sorted merge
without the two-table match/skip/native/blockpass pipeline, beating the previous
full-Q3 blockpass arm by 6.32%/5.64% at t1 and 11.10%/9.54% at t4
(feedback 0092). The straight-line 32-lane semi mask filter wins another
3.17-4.45% and selects `buildmaskfast_vec` / `parallel4_buildmaskfast_vec`
(feedback 0093). The merge-mask matrix adds match_mask to single-thread full Q3
and keeps parallel4 unmasked (feedback 0095). SSE2 direct bitset packing cuts
the semi rebuild 5-9x to 17/43 us (feedback 0096). Full Q3 totals 10.349 ms at
SF1 and 21.436 ms at SF2 single-thread against DuckDB 50.616/98.292 ms
(0.204468/0.218081, 4.89x/4.59x, exact) and 2.787/5.664 ms four-thread against
21.457/38.734 ms (0.129889/0.146229, 7.70x/6.84x, exact). The full limitations
and gate reasons live in
`docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/plan-suite.json`,
feedback 0063-0096.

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

| Component            | What is specialized                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | Evidence                                                                                       |
| -------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| accumulator strategy | direct, masked, packed and vector are measured per query and scale                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0055, 0057, 0061                                                                               |
| present groups       | prepare scans raw group columns; absent groups get no accumulators                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0059                                                                                           |
| vector widths        | every pair of sums whose per-lane batch bound fits 32-bit shares a 64-bit lane; product nodes whose admitted bound fits 32-bit use narrow multiply; otherwise exact 64-bit                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | 0061, 0062                                                                                     |
| CPU flow             | freeze passthru keeps one merge-masked `vpaddq {%k}`; split low/high halves before horizontal reduction; explicit mask8 and unroll ablations were rejected/unresolved                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | 0061, 0062                                                                                     |
| join layout          | compact sums use the plan aggregate count as stride; 32-bit counts are selected when probe rows fit UINT32_MAX; fused clear rejected on single-thread Q3                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | 0064                                                                                           |
| join filter/threads  | runtime filter is selected from score = load * reject with threshold 0.23; parallel Q3 carries the grid slot-partition layout and requires workers = DuckDB threads = affinity                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | 0065                                                                                           |
| join perf path       | enabled filter uses one aligned blocked-bloom word; immutable io pointers are hoisted at entry; scalar branchless predicate rejected (vectorized mask next)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | 0066                                                                                           |
| join algorithm       | sorted merge admitted when build key strictly increases, probe key is non-decreasing and passing build rows fit capacity; hash fallback remains; optional exact dense customer mktsegment semi-join membership filters the build side                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | 0068, 0088                                                                                     |
| join parallel build  | four-thread Q3 carries 256-bucket two-level hash build with bucket-local chains; single-thread two-level rejected (+3.3%)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | 0069                                                                                           |
| join runtime filter  | dense-domain bitmap admitted when range fits bloom_bits (-12% SF1); granule pruning admitted for narrow build key ranges (-71%), rejected for broad Q3 (+10%)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | 0070, 0071                                                                                     |
| join parallel merge  | four-thread Q3 splits sorted merge by build-row key windows with binary-searched probe ranges and disjoint dense table slices; t4 improves -54%/-56%                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | 0073                                                                                           |
| join merge cleanup   | single-thread clean admission drops key-zero branch and dead carried zero stores (-2.28%/-1.93%); parallel clean rejected at t4 (+1.3-1.5%)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | 0074                                                                                           |
| join merge mask      | build predicates compact to a branchless 32-row mask; bounds-free lowering wins t1 -6.19%/-5.68%, t4 -1.07%/-2.07%; 8-lane match-run masks win t1 -11.20%/-10.33%, t4 -4.67%/-5.14%; 8-lane skip-run masks win t1 -3.50%/-3.66%, t4 -1.01%/-1.47%; host-native target wins t1 -11.24%/-10.14%, t4 -8.26%/-8.76%; 16-lane skip masks win t1 -5.18%/-4.30%, t4 -1.60%/-2.23%; fused skip/match key reuse wins t1 -5.62%/-4.47%, t4 -0.88%/-0.56% below margin (wide-skip kept); perf-model says local plateau not hardware limit (57.9 cycles/group, 79 instr, IPC 1.36), and native vector build mask wins t1 -2.00%/-1.76%, t4 -3.88%/-3.21% with 4/4 grids resolved; condition shortcuts, predicate-in-skip, next-block prefetch and vector pass rejected; register accumulation sub-margin (-0.55%/-0.91%); block-buffered pass aggregation with prefetch wins -6.58%/-6.10% t1, -5.21%/-5.23% t4 (LLC misses -83.2%); prefetch-pass rejected (+0.50% cycles despite -92.6% LLC misses); probe prefilter rejected (+13.8%); dense output no-clear protocol with per-partition groups_seen and garbage-prefill gate cuts Q3 t4 7.31->3.49 ms SF1 and 14.85->6.99 ms SF2, suite 11.43x; block/predicate key caches and flat/early fused variants rejected at t1/t4 margin; full three-table Q3 adds an exact dense customer mktsegment semi-join phase and membership-filtered build mask (feedback 0088), a full-Q3 strategy sweep selects build-mask-fast sorted merge, its straight-line 32-lane semi mask vector path, a per-thread-shape merge mask matrix (match_mask at t1, unmasked parallel4 at t4), and SSE2 direct semi bitset packing (feedback 0092-0096) | 0075, 0076, 0077, 0078, 0079, 0080, 0081, 0082, 0083, 0084, 0085, 0088, 0092, 0093, 0095, 0096 |
| multi-table planning | DPsub-style cost-based join order tool with Q3/Q5/Q10 models; full three-table Q3 execution uses an exact dense customer mktsegment semi-join membership set in the sorted-merge build mask (feedback 0088), carries the timed semi phase through the parallel grid at four threads (feedback 0089), and rebuilds memberships branchlessly via byte staging/SWAR packing, full-domain sequential staging, and SSE2 direct bitset-word packing with a portable SWAR fallback (feedback 0090-0091, 0096); a full-Q3 strategy sweep selects build-mask-fast sorted merge over the two-table blockpass pipeline, a straight-line 32-lane semi filter selects its vector variant, and a per-thread-shape mask matrix enables match_mask at t1 while keeping parallel4 unmasked (feedback 0092-0095); planner stays offline                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | 0072, 0088, 0089, 0090, 0091, 0092, 0093, 0095, 0096                                           |
| input allocator      | default `fread_huge`; `mmap_ro` wins load/startup/e2e but loses Q6 query; jparser-style buddy loses on single large input                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | 0060                                                                                           |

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
python3 scripts/auto_plan.py --suite docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/manifest.json \
  --out docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/plan-suite.json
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
