# feedback/

Numbered design notes: one file per decision, proposal, measurement, or rejected
idea, in the order it was written. The convention matches the other members of
this family -- a `feedback/NNNN-slug.md` file with front-matter and a fixed
section shape, so a reader can tell at a glance what was decided, on what
evidence, and what is still open.

Current timing authority: 0052 corrects the shared-table clear protocol and
withdraws affected historical fused-clear claims. 0053 records correct-protocol
one-percent optimization rounds and fresh DuckDB 2.0.1 comparisons. 0054 adds
the independent complete Q6 encoded pipeline, native target and package energy.
0055 adds bounded composable flow IR and complete Q1 physical-host evidence.
0056 adds the packed vector accumulator and its physical Q1 evidence.
0057 expands validation to complete Q1 and Q6 at both scales plus randomized
plans, with per-plan strategy decisions. 0058 adds cache-tiled vector row lanes
and freeze-preserved merge-masked accumulation for Q1/Q6. 0059 adds admitted
present-group specialization to the vector code generator. 0060 measures six
input allocator candidates per query and scale and keeps the measured best
practice instead of assuming one universal allocator. 0061 attacks the Q1
vector port bottleneck with admitted sum-width packing and narrow multiply
dynamic implementation, while moving the freeze-passthru pattern into jitkit.
0062 generalizes the dynamic packing to all pairs allowed by the per-lane
batch bound and splits low/high halves before horizontal reduction. 0063 moves
comparison evidence to a multi-scenario TPC-H suite (Q1/Q3/Q6 at SF1/SF2),
adds shared source identity and suite-level `auto_plan` gates, and keeps the
SOTA claim explicitly bounded because only 3 of 22 queries and one partial
join shape are measured. 0064 promotes bounds-derived compact sums and 32-bit
counts for the single-thread Q3 join layout after paired grid ablations. 0065
rejects sequential-looking low-hash build order, selects the runtime filter
from admitted cardinality/load with threshold 0.23, and aligns four-thread Q3
workers, pinned cores and DuckDB threads with DuckDB top-10 verification. 0066
uses kernel perf attribution to add an aligned blocked-bloom word and hoisted io
pointers, promotes both through adaptive candidates, and rejects the scalar
branchless predicate block with paired grid numbers. 0067 records the join
optimization methodology and ordered research directions: industry architecture,
theory-first cost bounds, sorted merge join, ClickHouse-style concurrent build,
theory-driven filters, granule pruning and multi-table TPC-H cost-based order.
0068 implements admitted sorted merge join for ordered keys, promotes it when
validation proves ordering/capacity, and reports 43.8%/38.2% single-thread wins.
0069 implements ClickHouse-style 256-bucket two-level hash, rejects it at t1
(+3.3%) and carries it at t4 (-6.7% SF1, -6.2% SF2). 0070 adds a dense-domain
bitmap runtime filter from the fidx cost model, winning -12% vs blocked bloom
when the key range fits bloom bits and rejecting SF2 by range. 0071 implements
256-row granule pruning, rejecting broad-key Q3 (+10.2%) and winning -71.3% for
clustered build keys. 0072 delivers the first multi-table lever: a DPsub-style
cost-based join order/physical algorithm planner with tests and a Q3/Q5/Q10
model receipt, while keeping multi-table execution and SOTA coverage bounded.
0073 parallelizes sorted merge by build-row key windows, winning -54.1%/-55.9%
at four-thread SF1/SF2 and superseding the two-level hash t4 suite arm. 0074
uses perf counters and assembly to reject block/fused/vector merge cursors, then
removes dead per-group work for a paired -2.28%/-1.93% single-thread win while
keeping the faster parallel t4 arm. 0075 compacts build predicates into a
branchless 32-row passing mask, winning -2.60%/-2.07% at t1 over clean and
-4.61%/-3.51% at t4 over the previous parallel champion. 0076 rejects probe
predicate row compaction (+13.8% smoke regression) because sorted merge
evaluates the probe predicate only on matching keys and conditional joined rows
are far sparser than the global predicate pass rate. 0077 lowers the build mask
as a bounds-free full-block vector compare with a scalar tail, winning -6.19%/
-5.68% at t1 and -1.07%/-2.07% at t4; the final suite geometric mean is
0.130930 (7.64x), eight wins, zero unresolved, worst 0.346742, still bounded-
specialized-suite with general_sota=false. 0078 replaces the sorted-merge match
loop with explicit 8-lane vector key-equality and i32 predicate masks, set-bit
pass accumulation and branchless run-length advance, winning -11.20%/-10.33% at
t1 and -4.67%/-5.14% at t4; it also fixes the sorted gate flag reset and covers a
12-row match run. The refreshed suite reaches 0.124441 (8.04x), eight wins, zero
unresolved, worst 0.315811, still bounded-specialized-suite with general_sota=false.
0079 adds a symmetric 8-lane vector skip-run mask with ctz advance and a scalar
tail, winning -3.50%/-3.66% at t1 and -1.01%/-1.47% at t4; the suite reaches
0.123361 (8.11x), eight wins, zero unresolved, worst 0.302596, still
bounded-specialized-suite with general_sota=false. 0080 adds host-native target
compilation via `jitkit_target_host`, lowering explicit 8-lane masks to
AVX-512 mask-register compares and winning -11.24%/-10.14% at t1 and
-8.26%/-8.76% at t4. A compact generic mask lowering measured only -0.45% and
was rejected; AVX2-only `x86-64-v3` measured 16.84 ms versus 16.62 ms for host
native. The suite reaches 0.116402 (8.59x), eight wins, zero unresolved, worst
0.281743, still bounded-specialized-suite with general_sota=false.
0081 widens skip-run masks to 16 lanes on the native target, winning
-5.18%/-4.30% at t1 and -1.60%/-2.23% at t4; compact combined match-mask
lowering regressed ~4% on native and was reverted. Suite geomean 0.116541
(8.58x), eight wins, zero unresolved, worst 0.274104, still
bounded-specialized-suite with general_sota=false. 0082 first attributes the
current kernel with kernel-only perf counters, predicate extremes, flag
ablations and dynamic block statistics: skip/match/pass loops dominate samples,
build-mask's 1.3% sample share still underpins a -11.5% branch-miss ablation
delta, and LLC miss latency is overlapped (a one-block-ahead prefetch pipeline
cut LLC misses 92.6% but raised cycles 0.50% and instructions 24%, so it was
reverted). Fused skip/match key reuse then removes the separate 8-lane match
key load/compare on 93.6% of SF1 groups and falls back for long or boundary
runs, winning -5.62%/-4.47% at t1; t4 leads -0.88%/-0.56% stay below the 1%
margin and keep the wide-skip parallel4 arm. Suite geomean 0.115833 (8.63x),
eight wins, zero unresolved, worst 0.272543, still bounded-specialized-suite
with general_sota=false. 0083 builds a perf cycle model of the fused kernel:
57.9 cycles and 79 instructions per group at IPC 1.36, with skip/fastcond
34.5%, pass 32.6% and predicate 14.4% samples; pass-loop ablation saves 9.14M
cycles (-21.7%) and build-mask ablation costs +19.9%. Condition shortcuts,
mask formulas, predicate-in-skip, next-block prefetch and vector pass are
rejected; register accumulation is sub-margin (-0.55% to -0.91%). Vectorizing
the 32-row build mask to two 16-lane i32 compares (fallback for other types)
cuts object size 4800 to 4040 bytes and compile CPU (~52 to ~39 ms), and wins
-2.0%/-1.8% at t1 and -3.9%/-3.2% at t4; auto-plan carries
fused_vec_buildmask on all four grids. Suite geomean 0.113796 (8.79x), eight
wins, zero unresolved, worst 0.264561, still bounded-specialized-suite with
general_sota=false and structural headroom in probe-key reuse and pass-load
latency. 0084 amortizes pass aggregation over the existing 32-row build block:
fast-path pass groups record out, p and pass_mask in 32-entry stack buffers and
prefetch aggregate columns at p..p+7; block-end flush aggregates entries in
recording order. LLC load misses fall 81,463 to 13,667 (-83.2%), cycles
41.27M to 38.80M (-5.99%), A/B median -6.87%; 21-round grids win
-6.58%/-6.10% at t1 and -5.21%/-5.23% at t4, resolving all four plans for
fused_vec_blockpass. Suite geomean 0.112282 (8.91x), eight wins, zero
unresolved, worst 0.258189, still bounded-specialized-suite with
general_sota=false. 0085 attributes the remaining Q3 t4 gap to the timed
grid/bench capacity-wide single-threaded output clear (48 MB at SF1 t4, about
half its 7.31 ms sample); dense sorted merge overwrites its written
`[0, groups_seen)` prefix and never reads prior output, so the kernel now
stores per-partition groups_seen, exactness garbage-prefills outputs and reads
the prefix, and dense timed arms skip capacity clear while hash arms keep the
one-clear protocol. Four grids resolve blockpass with 6.77%-9.92% leads; SF1
Q3 moves to 13.386/3.493 ms at t1/t4 and SF2 to 27.053/6.989 ms. Suite
geomean 0.087523 (11.43x), eight wins, zero unresolved, worst 0.189340,
still bounded-specialized-suite with general_sota=false; nine kernel
candidates (predicate prefetch/cache, key block cache, flush register
accumulator, flat skip/mask loops, early predicate mask, fused run ctz,
packed fused fast path) are rejected for margin or t4 regressions. 0087
sweeps build/probe selectivity on the blockpass kernel: sparse pass is a
fixed scan plus ~8 ns/group, high probe pass density drives flush to 10.9 ms
at SF1, high build cardinality exposes per-group overhead, and Q3 cycles are
loop-carried latency bound on the merge position chain. Flush register
accumulation (instructions -3.4%), fused mask algebra (instructions -3.85%)
and a cached probe-block prototype (+22.6%) are rejected; no source change.
0088 adds full three-table TPC-H Q3 execution: an exact dense customer
mktsegment semi-join membership set is rebuilt each round and tested on
`orders.o_custkey` inside the sorted-merge build mask, while the two-table path
is unchanged when the filter is off. Corpus export and `compare_q3.py` gain
`orders.o_custkey`/`customer` support and a full three-table SQL check. Full Q3
SF1/SF2 totals 12.451/25.261 ms against DuckDB 48.835/96.506 ms (ratios
0.254958/0.261755, 3.92x/3.82x, exact); the refreshed 10-scenario suite reports
geometric mean 0.108860 (9.19x), ten wins, zero unresolved, worst 0.261755,
`matches_tree: true`, still bounded-specialized-suite with `general_sota=false`.
The original eight two-table scenarios stay at 0.087708 (11.40x) within noise;
four-thread full Q3 remains future work. 0089 closes that gap: a semi-aware grid
entry point carries the timed customer membership rebuild through each parallel
candidate visit, rejects hash candidates when the filter is set, and enlarges
the `JOIN_GRID_ONLY` name buffers so long candidate names isolate one engine.
Full Q3 SF1/SF2 totals are 12.497/25.558 ms at t1 and 3.809/7.524 ms at t4
against DuckDB 49.854/98.234 and 21.609/38.385 ms (ratios 0.250679/0.260172 and
0.176260/0.196021, 3.99x/3.84x and 5.67x/5.10x, exact). The complete-Q3
8-scenario suite reports geometric mean 0.108480 (9.22x), eight wins, zero
unresolved, worst 0.260172, `matches_tree: true`, complete queries
`[q1, q3, q6]` of 22, still bounded-specialized-suite with `general_sota=false`.
0090 attacks the serial semi membership rebuild: branchless byte staging plus
SWAR packing halves the phase (0.539/1.048 ms -> 0.256/0.514 ms at t1) and wins
paired A/B 7/7 in all scenarios (-3.05%/-2.65% t1, -8.70%/-7.08% t4, predeclared
1% margin). The refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals
12.131/24.799 ms t1 and 3.426/6.944 ms t4 against DuckDB 49.339/98.400 and
21.313/37.286 ms (ratios 0.245873/0.252025 and 0.160764/0.186238), geometric
mean 0.104897 (9.53x), eight wins, zero unresolved, worst 0.252025,
`matches_tree: true`, still bounded-specialized-suite with `general_sota=false`.
0091 removes the per-row range check from the semi staging scan by deriving the
dense range from the full inner key domain and writing sequential inner keys
directly by row index. Paired 11-round A/B wins 11/11 at t1 (-1.61%/-1.45%) and
10-11/11 at t4 (-4.85%/-5.45%) with the semi phase halved again
(0.256/0.518 ms -> 0.097/0.199 ms t1). The refreshed complete-Q3 suite reports
Q3 full SF1/SF2 totals 11.993/24.494 ms t1 and 3.367/6.580 ms t4 against
DuckDB 49.150/98.514 and 21.231/37.586 ms (ratios 0.244020/0.248632 and
0.158575/0.175069), geometric mean 0.103301 (9.68x), eight wins, zero
unresolved, worst 0.248632, `matches_tree: true`, still
bounded-specialized-suite with `general_sota=false`.
0092 sweeps semi-aware sorted-merge strategies with 21 rounds and 1% margin: for
full Q3 the two-table blockpass pipeline is not optimal; the simpler
buildmaskfast arm wins all four formats by 5.6-11.1% over blockpass
(`sorted_merge_[parallel4_]buildmaskfast_c32_hoist`), with auto_plan carrying it
forward. The two-table promotion stays unchanged; full Q3 selects buildmaskfast
at t1 and parallel4_buildmaskfast at t4. The refreshed complete-Q3 suite reports
Q3 full SF1/SF2 totals 11.335/23.218 ms t1 and 2.984/6.016 ms t4 against
DuckDB 50.946/97.112 and 20.951/38.676 ms (ratios 0.222490/0.239084 and
0.142447/0.155537), geometric mean 0.099453 (10.05x), eight wins, zero
unresolved, worst 0.239084, `matches_tree: true`, still
bounded-specialized-suite with `general_sota=false`.
0093 replaces the ctz loop in the vector build-mask semi filter with
straight-line 32-lane membership tests. The new buildmaskfast_vec candidates win
all four semi-aware 21-round grids by 3.17-4.45% over scalar buildmaskfast
(10.341/22.072 ms t1, 2.702/5.674 ms t4) and resolve 1 of 1 in auto_plan. The
refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals 10.824/22.228 ms t1
and 2.885/5.798 ms t4 against DuckDB 49.912/99.225 and 20.710/37.694 ms
(ratios 0.216860/0.224018 and 0.139325/0.153811), geometric mean 0.098398
(10.16x), eight wins, zero unresolved, worst 0.224018, `matches_tree: true`,
still bounded-specialized-suite with `general_sota=false`.
0095 explores an extensible full-Q3 merge-mask matrix on top of the straight-line
build mask: on single-thread, match_mask wins 3.63%/3.27% (SF1/SF2) while
skip_mask variants lose 6-35%; at four threads match_mask loses 1.40%/1.69%, so
the policy splits by thread shape (t1 match_mask enabled, t4 parallel4
unmasked). The refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals
10.448/23.406 ms t1 and 2.865/5.815 ms t4 against DuckDB 50.266/106.141 and
20.953/38.314 ms (ratios 0.207845/0.220513 and 0.136746/0.151784), geometric
mean 0.097041 (10.30x), eight wins, zero unresolved, worst 0.220513,
`matches_tree: true`, still bounded-specialized-suite with `general_sota=false`.
0096 explores three semi levers at once: byte membership lookup is rejected
(16-17% slower than L1 bitset), the ctz compact mask prototype is rejected
(13-23% slower), and SSE2 direct bitset-word packing with a portable SWAR
fallback is promoted (semi phase 93/191 -> 18/21 us; t4 total -3.54%/-2.36%
clearing 1%, t1 -0.96%/-0.63% below total margin but all-round wins and phase
5-9x smaller). The refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals
10.349/21.436 ms t1 and 2.787/5.664 ms t4 against DuckDB 50.616/98.292 and
21.457/38.734 ms (ratios 0.204468/0.218081 and 0.129889/0.146229), geometric
mean 0.095822 (10.44x), eight wins, zero unresolved, worst 0.218081,
`matches_tree: true`, still bounded-specialized-suite with `general_sota=false`.
0094 tested enabling the host-native target on the winning full-Q3
buildmaskfast_vec arm as temporary grid candidates; native is 4.44-8.23% slower
across all four formats (10.592->11.172 ms t1 SF1, 2.684->2.905 ms t4 SF1) and
is rejected before promotion. Temporary grid entries were reverted; source
digest and 0093 suite receipts are unchanged.
0097 explores skip methods, sorted block stride and the match_mask interaction
in one round: scalar skip beats unroll/SSE/gallop/prefetch/AVX2 methods, and a
sorted-probe last-key block check with N=8 wins the stride microbench and the
21-round grids. The block accelerates the scalar skip enough that match_mask
now wins at four threads too: block8 + match_mask cuts full-Q3 t1 5.10%/6.18%
and t4 6.70%/7.58%. The refreshed complete-Q3 suite reports Q3 full SF1/SF2
totals 9.722/19.975 ms t1 and 2.579/5.207 ms t4 against DuckDB 49.930/96.891
and 20.641/38.352 ms (ratios 0.194712/0.206162 and 0.124953/0.135764),
geometric mean 0.093351 (10.71x), eight wins, zero unresolved, worst 0.206162,
`matches_tree: true`, still bounded-specialized-suite with `general_sota=false`.
0098 explores match-block width and semi membership vectorization in one round:
match-block width 4/16 loses 1.0-7.2% to width 8 and is reverted; a
runtime-dispatched AVX-512 gather host helper behind `semi_filter_vec` cuts the
semi lookup microbench 1.431/2.865 -> 0.544/1.091 ms and full-Q3 grids
15.27%/15.85% at t1 and 13.45%/14.34% at t4 (all four auto_plan receipts carry
semivec, scalar fallback exact). The refreshed complete-Q3 suite reports Q3
full SF1/SF2 totals 8.122/16.806 ms t1 and 2.201/4.473 ms t4 against DuckDB
49.445/97.315 and 20.595/38.769 ms (ratios 0.164254/0.172702 and
0.106886/0.115385), geometric mean 0.085628 (11.68x), eight wins, zero
unresolved, worst 0.172702, `matches_tree: true`, still
bounded-specialized-suite with `general_sota=false`.
0099 explores the stopped skip-block tail: a branchless binary search over the
stopped full block removes the scalar skip exit branch, winning full-Q3 t1
8.32%/7.23% and t4 4.88%/3.91%; SSE/AVX vector tails and block widths 4/16 are
rejected (blk8bin wins all four medians, t4 SF2 sub-margin tie recorded).
The refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals 7.526/15.626 ms
t1 and 2.106/4.283 ms t4 against DuckDB 50.448/98.179 and 20.868/37.871 ms
(ratios 0.149179/0.159155 and 0.100922/0.113085), geometric mean 0.082881
(12.07x), eight wins, zero unresolved, worst 0.159155, `matches_tree: true`,
still bounded-specialized-suite with `general_sota=false`.
0100 explores match latency and skip-to-match handoff in one batch: prefetching
probe predicate columns at the stopped skip block wins t1 2.40%/2.50% but does
not pay at t4 (SF1 sub-margin tie, SF2 +1.16%), so only single-thread admission
enables it; direct binary handoff is rejected (+1.4-11.7% slower) and reverted,
and the 8-lane vector match remains fastest in the match microbench. The
refreshed complete-Q3 suite reports Q3 full SF1/SF2 totals 7.354/15.227 ms t1
and 2.135/4.286 ms t4 against DuckDB 50.970/98.397 and 21.783/37.940 ms
(ratios 0.144291/0.154747 and 0.098027/0.112974), geometric mean 0.081925
(12.21x), eight wins, zero unresolved, worst 0.154747, `matches_tree: true`,
still bounded-specialized-suite with `general_sota=false`.
0101 is a rejected diagnostic round: skip-block branchless strip-mining
(`u2/u4/u8/u4stop`) is flat to slower than `blk8bin` (+0.8 to +19% microbench),
and a combined i32 build predicate + semi AVX-512 helper prototype leads t1
only 0.22%/0.68% (below the 1% margin, compile-CPU tie-break) while regressing
t4 5.25%/6.39% (inline variant t1 -1.02%, t4 +5.36%). The prototype was
reverted; source stays at 0100 digest `246635f9…` and the 0100 suite remains
valid; negative receipts are archived under
`docs/receipts/join-fullq3-build-filter-diagnostic-2026-12-19/`.

```text
---
id: "0001"
title: "..."
status: done            # proposal | in-progress | done | rejected
priority: P1 | P2 | P3
area: [plan, codegen, perf, tools, ...]
created: YYYY-MM-DD
updated: YYYY-MM-DD
target_gain: "..."
compat: "..."
---
```

Sections: **Summary**, **Architecture / Flow**, **Code targets**, **Verification
gates**, **Decision log**. A rejected proposal keeps the same file and flips
`status` to `rejected` with the measurement that killed it in the decision log --
deleting it would lose the reason.

A note is the durable record of *why*; the commit message records *what*.

| #                                                 | Title                                                                      | Status   |
| ------------------------------------------------- | -------------------------------------------------------------------------- | -------- |
| [0001](0001-milestone-one.md)                     | Milestone one: TPC-H Q1 from a plan                                        | done     |
| [0002](0002-autonomy-loop.md)                     | The autonomy loop                                                          | done     |
| [0003](0003-masked-simd-and-tolerance.md)         | masked_simd measured; exactness gate corrected                             | done     |
| [0004](0004-prefilter-and-cost-split.md)          | prefilter rejected; the cost split                                         | done     |
| [0005](0005-vec4-and-margin-rule.md)              | vec4: the cost split named the bottleneck                                  | done     |
| [0006](0006-per-plan-decisions-and-plan-space.md) | Decisions are per plan                                                     | done     |
| [0007](0007-open-domain-and-the-moat.md)          | Open domain; the closed domain is not the moat                             | done     |
| [0008](0008-hash-vec4-and-domain-cost.md)         | hash_vec4; domain cost +-4%                                                | done     |
| [0009](0009-block-pruning-and-layout.md)          | Block pruning pays on clustered data only                                  | done     |
| [0010](0010-local-partial-stage.md)               | A second operator stage: block-local accumulation                          | done     |
| [0011](0011-join-pipeline.md)                     | The join pipeline as a reference                                           | done     |
| [0012](0012-join-kernel.md)                       | The join kernel exists and is exact; at SF1 it loses to DuckDB             | done     |
| [0048](0048-physical-duckdb2-baseline.md)         | Physical-host baseline against DuckDB 2.0.1                                | done     |
| [0049](0049-compact-counts-physical.md)           | Compact counts pass both physical-host scales                              | done     |
| [0050](0050-single-pass-build-buffer.md)          | Buffered build correctness; historical timing needs remeasurement          | done     |
| [0051](0051-late-stage-margin-and-batch.md)       | One-percent floor; historical b8 timing needs remeasurement                | done     |
| [0052](0052-timed-clear-protocol.md)              | Correct the timed clear barrier and withdraw affected claims               | done     |
| [0053](0053-count-entry-late-stage.md)            | Count entry gains and corrected DuckDB 2.0.1 comparisons                   | done     |
| [0054](0054-q6-encoded-pipeline.md)               | Q6 encoded fusion, native target and paired package energy                 | done     |
| [0055](0055-composable-flow-q1.md)                | Composable flow IR and complete Q1 physical-host evidence                  | done     |
| [0056](0056-packed-vector-accumulator.md)         | Packed vector accumulator: branchless mask and physical Q1 gain            | done     |
| [0057](0057-expanded-validation-q1-q6.md)         | Expanded validation: complete Q1/Q6, per-plan decisions, random plans      | done     |
| [0058](0058-vector-tile-q1-q6.md)                 | Cache-tiled vector row lanes: Q1 and Q6 physical gains                     | done     |
| [0059](0059-present-group-vector.md)              | Present-group specialization for vector accumulation                       | done     |
| [0060](0060-flow-allocator.md)                    | Measured flow input allocators: hugepage default, mmap startup trade       | done     |
| [0061](0061-cpu-pipeline-vector.md)               | CPU pipeline: dynamic sum-width packing and narrow multiply                | done     |
| [0062](0062-multipack-pipeline.md)                | CPU pipeline: batch-lane multi-pair packing and split-half reduction       | done     |
| [0063](0063-tpch-suite-and-sota.md)               | Multi-scenario TPC-H suite, source identity and SOTA boundary              | done     |
| [0064](0064-join-resource-layout.md)              | Q3 join resource layout: compact sums and 32-bit counts                    | done     |
| [0065](0065-join-cardinality-adaptive.md)         | Join build order, adaptive runtime filter and aligned threads              | done     |
| [0066](0066-join-perf-paths.md)                   | Perf-guided join: blocked bloom, hoisted pointers, rejected mask           | done     |
| [0067](0067-join-methodology-research.md)         | Join methodology and ordered research roadmap                              | done     |
| [0068](0068-sorted-merge-join.md)                 | Sorted merge join admission and single-thread promotion                    | done     |
| [0069](0069-two-level-bucket-build.md)            | 256-bucket two-level hash: t4 win, t1 rejection                            | done     |
| [0070](0070-theory-bitmap-filter.md)              | Dense-domain bitmap runtime filter: theory and SF1 win                     | done     |
| [0071](0071-granule-runtime-filter.md)            | Granule-level runtime filter: narrow-key win, broad-key rejection          | done     |
| [0072](0072-multi-table-join-order.md)            | DPsub-style cost-based join order planner and multi-table boundary         | done     |
| [0073](0073-parallel-key-range-merge.md)          | Key-range parallel sorted merge: t4 -54%/-56%                              | done     |
| [0074](0074-merge-cleanup.md)                     | Sorted merge perf split, rejected cursors and 2% dead-work cleanup         | done     |
| [0075](0075-build-predicate-mask.md)              | Build-predicate 32-row mask compaction: t1 -2.6%, t4 -4.6%                 | done     |
| [0076](0076-probe-filter-rejected.md)             | Probe predicate row compaction rejected (+13.8%)                           | rejected |
| [0077](0077-build-mask-full-block.md)             | Bounds-free full-block build mask lowering: t1 -6.2%, t4 -2.1%             | done     |
| [0078](0078-match-run-mask.md)                    | 8-lane match-run vector masks: t1 -11%, t4 -5% and gate fix                | done     |
| [0079](0079-skip-run-mask.md)                     | 8-lane skip-run vector masks: t1 -3.5%, t4 -1.5%                           | done     |
| [0080](0080-native-target.md)                     | Host-native join target: t1 -11%, t4 -8.5%; suite 8.59x                    | done     |
| [0081](0081-wide-skip.md)                         | 16-lane skip masks: t1 -5.2%/-4.3%, t4 -1.6%/-2.2%                         | done     |
| [0082](0082-fused-skip-match.md)                  | Fused skip/match key reuse: t1 -5.6%/-4.5%; t4 below margin                | done     |
| [0083](0083-vector-build-mask.md)                 | Perf model limit check; vector build mask: -2.0%/-1.8% t1, -3.9%/-3.2% t4  | done     |
| [0084](0084-block-pass-buffer.md)                 | Block-buffered pass aggregation: -6.6%/-6.1% t1, -5.2%/-5.2% t4            | done     |
| [0085](0085-dense-output-no-clear.md)             | Dense output no-clear protocol: Q3 t4 7.31->3.49 ms; suite 11.43x          | done     |
| [0087](0087-shape-sweep-and-latency-model.md)     | Shape sweep and latency model; three candidates rejected                   | done     |
| [0088](0088-full-q3-semi-join.md)                 | Full three-table Q3: dense customer mktsegment semi-join, suite 9.19x      | done     |
| [0089](0089-full-q3-parallel-grid.md)             | Parallel full Q3 via semi-aware grid; complete-Q3 suite 9.22x              | done     |
| [0090](0090-semi-fill-scratch-pack.md)            | Branchless byte staging + SWAR semi fill: t4 -7-9%; suite 9.53x            | done     |
| [0091](0091-semi-fill-sequential-keys.md)         | Full-domain sequential semi staging: t1 -1.5%, t4 -5%; suite 9.68x         | done     |
| [0092](0092-full-q3-strategy-sweep.md)            | Full-Q3 strategy sweep selects buildmaskfast; suite 10.05x                 | done     |
| [0093](0093-semi-mask-straight-line.md)           | Straight-line 32-lane semi mask: t4 -3.2-3.5%; suite 10.16x                | done     |
| [0094](0094-native-target-rejected-full-q3.md)    | Native target rejected for full Q3: 4.4-8.2% slower; no source change      | done     |
| [0095](0095-full-q3-mask-matrix.md)               | Full-Q3 merge mask matrix: t1 match_mask -3.4%, t4 unmasked; suite 10.30x  | done     |
| [0096](0096-semi-fill-sse2-direct-pack.md)        | SSE2 direct semi bitset packing (SWAR fallback); suite 10.44x              | done     |
| [0097](0097-sorted-merge-skip-block.md)           | Sorted-merge skip block N=8: t1 -5-6%, t4 -7-8%; suite 10.71x              | done     |
| [0098](0098-semi-vector-filter.md)                | SIMD semi mask helper: t1 -15-16%, t4 -13-14%; suite 11.68x                | done     |
| [0099](0099-probe-skip-binary-tail.md)            | Binary skip tail: t1 -7-8%, t4 -4-5%; suite 12.07x                         | done     |
| [0100](0100-match-prefetch.md)                    | Match predicate prefetch (t1 only): -2.4-2.5%; suite 12.21x                | done     |
| [0101](0101-build-filter-diagnostic.md)           | Skip strip-mine and combined build filter rejected; no source change       | rejected |
| [0102](0102-q4-coverage.md)                       | Build-filter t4 layout attribution; Q4 coverage added                      | done     |
| [0103](0103-parquet-jit-vertical-slice.md)        | Parquet V1 reader + fused dictionary Q6 JIT vertical slice                 | done     |
| [0104](0104-parquet-write-io.md)                  | Parquet write slice, Snappy writer, IO byte budget and DuckDB readback     | done     |
| [0105](0105-parquet-jit-decode-io.md)             | JIT width-specialized read decode, fast Snappy and writer compressor       | done     |
| [0106](0106-parquet-decode-plans-io.md)           | Compiled decode plans, per-column writer codec and skip-profile budget     | done     |
| [0107](0107-parquet-write-jit-lane.md)            | Native JIT write encode lane, scalar fallback and generated-IR methodology | done     |
| [0108](0108-parquet-typed-encode.md)              | Typed direct-source dictionary/plain path, typed JIT plain kernels         | done     |
| [0109](0109-parquet-feature-decode.md)            | Mapped predicate decoders, feature-only JIT scan and rejected variants     | done     |
| [0110](0110-tpch-q14-coverage.md)                 | Q14 complete star join coverage 5/22; Q12 two-pass rejected                | done     |
| [0111](0111-join-gated-aggregate.md)              | Carried-gate SUM aggregates, Q14 single-pass one probe scan                | done     |
| [0112](0112-q14-join-elimination.md)              | Q14 hybrid flow total + promo join via PK/FK join elimination              | done     |
| [0113](0113-join-selectivity-strategy.md)         | Build-selectivity driven sparse/dense sorted-merge strategy                | done     |
| [0114](0114-sparse-skip-tuning.md)                | RHS-aware sparse skip block width and native target selection              | done     |
| [0115](0115-tpch-q15-coverage.md)                 | Q15 supplier revenue join coverage 6/22; dense alternatives checked        | done     |
| [0116](0116-tpch-q10-coverage.md)                 | Q10 complete quarter/R-returnflag join top-20 coverage 7/22                | done     |
| [0117](0117-tpch-q19-coverage.md)                 | Q19 three-branch OR join, container class and block32 policy 8/22          | done     |
