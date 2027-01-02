# feedback/

Numbered design notes: one file per decision, proposal, measurement, or rejected
idea. Each note uses front-matter and a fixed section shape so a reader can see
what was decided, on what evidence, and what remains open.

Current suite: 46 scenarios, 22 of 22 complete TPC-H queries, zero
unresolved, claim `general-tpch-sota` (`general_sota=true`).

No candidate hypothesis remains and `next_action=terminal`; latest receipts
are under `docs/receipts/tpch-suite-native-joinstream-2026-12-25/`.

The input-aligned fair arm reads identical raw TSV files and lands at
1.043x-1.292x of DuckDB time; see [0138](0138-tpch-input-aligned-fair-arm.md)
and `docs/receipts/fair-input-aligned-2026-12-22/`.

Durable methodology, admission rules and negative results live in the nmem
core note; this index is a map of the decision records.

## Conventions

- A note is the durable record of why; commit messages record what.
- Accepted notes carry their paired receipts, exactness check and decision log.
- Rejected notes keep the same file with status `rejected` and the measurement
  that killed the proposal; rejected candidates are not deleted.
- New notes must pass `make lint-docs` and keep tables/ASCII graphs within
  md-lint limits.

| #                                                            | Title                                                                                                      | Status   |
| ------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------- | -------- |
| [0001](0001-milestone-one.md)                                | Milestone one: TPC-H Q1 from a plan                                                                        | done     |
| [0002](0002-autonomy-loop.md)                                | The autonomy loop                                                                                          | done     |
| [0003](0003-masked-simd-and-tolerance.md)                    | masked_simd measured; exactness gate corrected                                                             | done     |
| [0004](0004-prefilter-and-cost-split.md)                     | prefilter rejected; the cost split                                                                         | done     |
| [0005](0005-vec4-and-margin-rule.md)                         | vec4: the cost split named the bottleneck                                                                  | done     |
| [0006](0006-per-plan-decisions-and-plan-space.md)            | Decisions are per plan                                                                                     | done     |
| [0007](0007-open-domain-and-the-moat.md)                     | Open domain; the closed domain is not the moat                                                             | done     |
| [0008](0008-hash-vec4-and-domain-cost.md)                    | hash_vec4; domain cost +-4%                                                                                | done     |
| [0009](0009-block-pruning-and-layout.md)                     | Block pruning pays on clustered data only                                                                  | done     |
| [0010](0010-local-partial-stage.md)                          | A second operator stage: block-local accumulation                                                          | done     |
| [0011](0011-join-pipeline.md)                                | The join pipeline as a reference                                                                           | done     |
| [0012](0012-join-kernel.md)                                  | The join kernel exists and is exact; at SF1 it loses to DuckDB                                             | done     |
| [0048](0048-physical-duckdb2-baseline.md)                    | Physical-host baseline against DuckDB 2.0.1                                                                | done     |
| [0049](0049-compact-counts-physical.md)                      | Compact counts pass both physical-host scales                                                              | done     |
| [0050](0050-single-pass-build-buffer.md)                     | Buffered build correctness; historical timing needs remeasurement                                          | done     |
| [0051](0051-late-stage-margin-and-batch.md)                  | One-percent floor; historical b8 timing needs remeasurement                                                | done     |
| [0052](0052-timed-clear-protocol.md)                         | Correct the timed clear barrier and withdraw affected claims                                               | done     |
| [0053](0053-count-entry-late-stage.md)                       | Count entry gains and corrected DuckDB 2.0.1 comparisons                                                   | done     |
| [0054](0054-q6-encoded-pipeline.md)                          | Q6 encoded fusion, native target and paired package energy                                                 | done     |
| [0055](0055-composable-flow-q1.md)                           | Composable flow IR and complete Q1 physical-host evidence                                                  | done     |
| [0056](0056-packed-vector-accumulator.md)                    | Packed vector accumulator: branchless mask and physical Q1 gain                                            | done     |
| [0057](0057-expanded-validation-q1-q6.md)                    | Expanded validation: complete Q1/Q6, per-plan decisions, random plans                                      | done     |
| [0058](0058-vector-tile-q1-q6.md)                            | Cache-tiled vector row lanes: Q1 and Q6 physical gains                                                     | done     |
| [0059](0059-present-group-vector.md)                         | Present-group specialization for vector accumulation                                                       | done     |
| [0060](0060-flow-allocator.md)                               | Measured flow input allocators: hugepage default, mmap startup trade                                       | done     |
| [0061](0061-cpu-pipeline-vector.md)                          | CPU pipeline: dynamic sum-width packing and narrow multiply                                                | done     |
| [0062](0062-multipack-pipeline.md)                           | CPU pipeline: batch-lane multi-pair packing and split-half reduction                                       | done     |
| [0063](0063-tpch-suite-and-sota.md)                          | Multi-scenario TPC-H suite, source identity and SOTA boundary                                              | done     |
| [0064](0064-join-resource-layout.md)                         | Q3 join resource layout: compact sums and 32-bit counts                                                    | done     |
| [0065](0065-join-cardinality-adaptive.md)                    | Join build order, adaptive runtime filter and aligned threads                                              | done     |
| [0066](0066-join-perf-paths.md)                              | Perf-guided join: blocked bloom, hoisted pointers, rejected mask                                           | done     |
| [0067](0067-join-methodology-research.md)                    | Join methodology and ordered research roadmap                                                              | done     |
| [0068](0068-sorted-merge-join.md)                            | Sorted merge join admission and single-thread promotion                                                    | done     |
| [0069](0069-two-level-bucket-build.md)                       | 256-bucket two-level hash: t4 win, t1 rejection                                                            | done     |
| [0070](0070-theory-bitmap-filter.md)                         | Dense-domain bitmap runtime filter: theory and SF1 win                                                     | done     |
| [0071](0071-granule-runtime-filter.md)                       | Granule-level runtime filter: narrow-key win, broad-key rejection                                          | done     |
| [0072](0072-multi-table-join-order.md)                       | DPsub-style cost-based join order planner and multi-table boundary                                         | done     |
| [0073](0073-parallel-key-range-merge.md)                     | Key-range parallel sorted merge: t4 -54%/-56%                                                              | done     |
| [0074](0074-merge-cleanup.md)                                | Sorted merge perf split, rejected cursors and 2% dead-work cleanup                                         | done     |
| [0075](0075-build-predicate-mask.md)                         | Build-predicate 32-row mask compaction: t1 -2.6%, t4 -4.6%                                                 | done     |
| [0076](0076-probe-filter-rejected.md)                        | Probe predicate row compaction rejected (+13.8%)                                                           | rejected |
| [0077](0077-build-mask-full-block.md)                        | Bounds-free full-block build mask lowering: t1 -6.2%, t4 -2.1%                                             | done     |
| [0078](0078-match-run-mask.md)                               | 8-lane match-run vector masks: t1 -11%, t4 -5% and gate fix                                                | done     |
| [0079](0079-skip-run-mask.md)                                | 8-lane skip-run vector masks: t1 -3.5%, t4 -1.5%                                                           | done     |
| [0080](0080-native-target.md)                                | Host-native join target: t1 -11%, t4 -8.5%; suite 8.59x                                                    | done     |
| [0081](0081-wide-skip.md)                                    | 16-lane skip masks: t1 -5.2%/-4.3%, t4 -1.6%/-2.2%                                                         | done     |
| [0082](0082-fused-skip-match.md)                             | Fused skip/match key reuse: t1 -5.6%/-4.5%; t4 below margin                                                | done     |
| [0083](0083-vector-build-mask.md)                            | Perf model limit check; vector build mask: -2.0%/-1.8% t1, -3.9%/-3.2% t4                                  | done     |
| [0084](0084-block-pass-buffer.md)                            | Block-buffered pass aggregation: -6.6%/-6.1% t1, -5.2%/-5.2% t4                                            | done     |
| [0085](0085-dense-output-no-clear.md)                        | Dense output no-clear protocol: Q3 t4 7.31->3.49 ms; suite 11.43x                                          | done     |
| [0087](0087-shape-sweep-and-latency-model.md)                | Shape sweep and latency model; three candidates rejected                                                   | done     |
| [0088](0088-full-q3-semi-join.md)                            | Full three-table Q3: dense customer mktsegment semi-join, suite 9.19x                                      | done     |
| [0089](0089-full-q3-parallel-grid.md)                        | Parallel full Q3 via semi-aware grid; complete-Q3 suite 9.22x                                              | done     |
| [0090](0090-semi-fill-scratch-pack.md)                       | Branchless byte staging + SWAR semi fill: t4 -7-9%; suite 9.53x                                            | done     |
| [0091](0091-semi-fill-sequential-keys.md)                    | Full-domain sequential semi staging: t1 -1.5%, t4 -5%; suite 9.68x                                         | done     |
| [0092](0092-full-q3-strategy-sweep.md)                       | Full-Q3 strategy sweep selects buildmaskfast; suite 10.05x                                                 | done     |
| [0093](0093-semi-mask-straight-line.md)                      | Straight-line 32-lane semi mask: t4 -3.2-3.5%; suite 10.16x                                                | done     |
| [0094](0094-native-target-rejected-full-q3.md)               | Native target rejected for full Q3: 4.4-8.2% slower; no source change                                      | done     |
| [0095](0095-full-q3-mask-matrix.md)                          | Full-Q3 merge mask matrix: t1 match_mask -3.4%, t4 unmasked; suite 10.30x                                  | done     |
| [0096](0096-semi-fill-sse2-direct-pack.md)                   | SSE2 direct semi bitset packing (SWAR fallback); suite 10.44x                                              | done     |
| [0097](0097-sorted-merge-skip-block.md)                      | Sorted-merge skip block N=8: t1 -5-6%, t4 -7-8%; suite 10.71x                                              | done     |
| [0098](0098-semi-vector-filter.md)                           | SIMD semi mask helper: t1 -15-16%, t4 -13-14%; suite 11.68x                                                | done     |
| [0099](0099-probe-skip-binary-tail.md)                       | Binary skip tail: t1 -7-8%, t4 -4-5%; suite 12.07x                                                         | done     |
| [0100](0100-match-prefetch.md)                               | Match predicate prefetch (t1 only): -2.4-2.5%; suite 12.21x                                                | done     |
| [0101](0101-build-filter-diagnostic.md)                      | Skip strip-mine and combined build filter rejected; no source change                                       | rejected |
| [0102](0102-q4-coverage.md)                                  | Build-filter t4 layout attribution; Q4 coverage added                                                      | done     |
| [0103](0103-parquet-jit-vertical-slice.md)                   | Parquet V1 reader + fused dictionary Q6 JIT vertical slice                                                 | done     |
| [0104](0104-parquet-write-io.md)                             | Parquet write slice, Snappy writer, IO byte budget and DuckDB readback                                     | done     |
| [0105](0105-parquet-jit-decode-io.md)                        | JIT width-specialized read decode, fast Snappy and writer compressor                                       | done     |
| [0106](0106-parquet-decode-plans-io.md)                      | Compiled decode plans, per-column writer codec and skip-profile budget                                     | done     |
| [0107](0107-parquet-write-jit-lane.md)                       | Native JIT write encode lane, scalar fallback and generated-IR methodology                                 | done     |
| [0108](0108-parquet-typed-encode.md)                         | Typed direct-source dictionary/plain path, typed JIT plain kernels                                         | done     |
| [0109](0109-parquet-feature-decode.md)                       | Mapped predicate decoders, feature-only JIT scan and rejected variants                                     | done     |
| [0110](0110-tpch-q14-coverage.md)                            | Q14 complete star join coverage 5/22; Q12 two-pass rejected                                                | done     |
| [0111](0111-join-gated-aggregate.md)                         | Carried-gate SUM aggregates, Q14 single-pass one probe scan                                                | done     |
| [0112](0112-q14-join-elimination.md)                         | Q14 hybrid flow total + promo join via PK/FK join elimination                                              | done     |
| [0113](0113-join-selectivity-strategy.md)                    | Build-selectivity driven sparse/dense sorted-merge strategy                                                | done     |
| [0114](0114-sparse-skip-tuning.md)                           | RHS-aware sparse skip block width and native target selection                                              | done     |
| [0115](0115-tpch-q15-coverage.md)                            | Q15 supplier revenue join coverage 6/22; dense alternatives checked                                        | done     |
| [0116](0116-tpch-q10-coverage.md)                            | Q10 complete quarter/R-returnflag join top-20 coverage 7/22                                                | done     |
| [0117](0117-tpch-q19-coverage.md)                            | Q19 three-branch OR join, container class and block32 policy 8/22                                          | done     |
| [0118](0118-tpch-q12-coverage.md)                            | Q12 two-pass shipmode counts, docs cleanup and branch hygiene 9/22                                         | done     |
| [0119](0119-q12-single-pass.md)                              | Q12 single-pass dual indicator SUMs; one scan, exact counts                                                | done     |
| [0120](0120-tpch-q8-coverage.md)                             | Q8 eight-table market share via exact dimension flags 10/22                                                | done     |
| [0121](0121-tpch-q7-coverage.md)                             | Q7 France/Germany shipping via revenue slices 11/22                                                        | done     |
| [0122](0122-tpch-q18-coverage.md)                            | Q18 dense three-carried quantity join and top-100 fold 12/22                                               | done     |
| [0123](0123-tpch-q11-coverage.md)                            | Q11 dense part build with global value threshold fold 13/22                                                | done     |
| [0124](0124-sorted-merge-deferred-group-accum.md)            | Sorted-merge deferred group accumulation: register locals, unroll clamp and admission                      | done     |
| [0125](0125-tpch-q5-coverage.md)                             | Q5 six-table Asia revenue via composite order-nation key 14/22                                             | done     |
| [0126](0126-tpch-q13-coverage.md)                            | Q13 zero-count LEFT JOIN distribution and per-case dynamic admission 15/22                                 | done     |
| [0127](0127-q12-predicate-flag.md)                           | Q12 row-local predicate flag: 4 predicates to 1 i32 flag, paired -52.3%/-49.0%                             | done     |
| [0128](0128-tpch-q17-coverage.md)                            | Q17 Brand#23/MED BOX correlated threshold via derived flag 16/22                                           | done     |
| [0129](0129-q19-predicate-closure.md)                        | Q19 combined OR closure single pass: paired -65.1%/-64.0%                                                  | done     |
| [0130](0130-q22-coverage-and-module-boundary.md)             | auto-bench data/hardware metrics, auto-plan models/next_action, Q22 -> 17/22                               | done     |
| [0131](0131-tpch-q9-coverage.md)                             | Q9 six-table nation-year profit via 175 group keys and exact atoms -> 18/22                                | done     |
| [0132](0132-optimization-patterns-and-q16-coverage.md)       | optimization patterns, tla-ts admission models, Q16 -> 19/22                                               | done     |
| [0133](0133-tpch-q21-coverage.md)                            | Q21 late-delivery closure, rare-dimension COUNT rule, tla-ts closure model -> 20/22                        | done     |
| [0134](0134-tpch-q20-coverage.md)                            | Q20 strict threshold closure, rare-dimension closure rule, tla-ts threshold model -> 21/22                 | done     |
| [0135](0135-tpch-q2-coverage.md)                             | Q2 European argmin closure, tla-ts argmin model, complete 22/22 coverage                                   | done     |
| [0136](0136-parquet-writer-reuse.md)                         | Parquet writer scratch-buffer reuse and unbuffered page writes, paired -4.5%/-4.5% bit-identical           | done     |
| [0137](0137-tpch-predicate-closure-terminal.md)              | Q7/Q14/Q15 row-local predicate closure and declared TPC-H suite terminal state                             | done     |
| [0138](0138-tpch-input-aligned-fair-arm.md)                  | Input-aligned raw TSV fair arm for Q2/Q20/Q21                                                              | done     |
| [0139](0139-small-sorted-merge-skip-block.md)                | Tiny predicate-free sorted merges use narrow scalar skip blocks, 50%-79% faster                            | done     |
| [0140](0140-native-fullchain-m0-m1.md)                       | Root raw source/sink and plan-driven relational JIT; native Q2 SF1/SF2 beats DuckDB full chain             | done     |
| [0141](0141-native-fullchain-m2-q20-q21.md)                  | Generic project node and Q20/Q21 plans; all six SF1/SF2 native duels beat DuckDB                           | done     |
| [0142](0142-native-fullchain-m3-dbgen-raw-queries.md)        | M3: full dbgen raw TSV exports and ten more TPC-H plans; 13 queries beat DuckDB                            | done     |
| [0143](0143-native-fullchain-m3-batch2-remaining-queries.md) | M3 batch 2: generic LEFT/LIKE/year/substr and remaining nine TPC-H queries; all 22 full-chain              | done     |
| [0144](0144-fullchain-raw-parser-fastpath.md)                | Native full-chain raw parser fast path: single-pass fields, SWAR line count, huge-page arrays              | done     |
| [0145](0145-fullchain-shared-buffer-reader.md)               | Native full-chain shared-buffer reader: one-pass scan, selection vectors, huge pages, compiled LIKE        | done     |
| [0146](0146-fullchain-group-kernel-fastpath.md)              | Full-chain group kernel fast path: output-key compare, sorted sequential groups, raw and join locality     | done     |
| [0147](0147-fullchain-optimization-framework.md)             | Full-chain optimization framework: policy module, node profiles, declarative rules and bounded heap top-N  | done     |
| [0148](0148-fullchain-scan-filter-fusion.md)                 | Full-chain tiled scan/filter fusion: tile reader, policy admission, dense compaction and next candidate    | done     |
| [0149](0149-fullchain-tiled-operator-fusion.md)              | Full-chain tiled scan-to-operator streaming: deferred filter chains, persistent group/join offsets         | done     |
| [0150](0150-fullchain-lazy-payload-materialization.md)       | Full-chain lazy payload materialization: deferred numeric decode after selective fused filters             | done     |
| [0151](0151-fullchain-fanout-liveness-like-domain.md)        | Full-chain multi-lever extensibility: fan-out, liveness, group domains and two-byte LIKE                   | done     |
| [0152](0152-fullchain-join-build-swap.md)                    | Full-chain semi/anti join build-swap: stream the larger scan chain and hash the materialized side          | done     |
| [0153](0153-vortex-inspired-columnar-source.md)              | Vortex-inspired lightweight columnar source: 8K zone blocks, FoR+bitpack, mmap and late price decode       | done     |
| [0154](0154-raw-domain-predicate-pushdown.md)                | Same-input raw-domain predicate pushdown with fast flat filter and conservative typed fallback             | done     |
| [0155](0155-tsv-sink-fast-formatting.md)                     | TSV sink fast-path formatting: single reserve, two-digit table and direct row terminators                  | done     |
| [0156](0156-parquet-lz4-probe.md)                            | Parquet write codec probe: optional LZ4_RAW support, rejected BSS/LZ4 auto defaults                        | done     |
| [0157](0157-string-search-routing.md)                        | String search routing: data-sampled anchor buffer scan and word kernels (custom index removed in 0158)     | done     |
| [0158](0158-fidx-test-only.md)                               | Use user fidx directly for test-only index adapter; remove custom index and unfair DuckDB index comparison | done     |
| [0159](0159-route-fix-and-index-head-to-head.md)             | Fix q16 compile regression via host string-key routing; fixture-only fidx vs legacy index test             | done     |
| [0160](0160-dense-domain-direct-join.md)                     | Wave 1: build-dominant dense-domain direct join; q16 improves, 44 receipts refreshed                       | done     |
| [0161](0161-host-only-join-compile-budget.md)                | Wave 1b: host-only join JIT skip cuts q16 compile; q16 SF1 0.514113, 44 receipts refreshed                 | done     |
| [0162](0162-cached-topn-string-compare.md)                   | Wave 1c: cached top-N mixed keys and byte-swapped string compare; terminal <=0.50 met                      | done     |
| [0163](0163-w2-short-circuit-closure.md)                     | Wave 2: cost-gated string short-circuit; q19 -5%; candidate closure audit and terminal state               | done     |
| [0164](0164-w3-dense-group-host-kernels.md)                  | Wave 3: dense direct groups, host column-key group kernels, word-wise hash and closure disposition plan    | done     |
| [0165](0165-w4-host-group-and-join-build.md)                 | Wave 4: typed inline host group kernels, normal-side host join builds and raw eligibility facts            | done     |
| [0166](0166-w5-host-scalar-filters-and-rank.md)              | Wave 5: host scalar filter kernels and ranked radix top-N                                                  | done     |
| [0167](0167-w6-host-project-and-string-filters.md)           | Wave 6: host project kernels and single-column string comparison filters                                   | done     |
| [0168](0168-w7-short-digit-scan.md)                          | Wave 7: bounded short-digit SWAR parsing for raw scans and lazy decode                                     | done     |
| [0169](0169-w8-host-single-key-group.md)                     | Wave 8: typed host single-key group kernels for dense, sorted and hash modes                               | done     |
| [0170](0170-w9-compact-lazy-offsets.md)                      | Wave 9: adaptive compact lazy row-offset materialization and single-pass selected decode                   | done     |
| [0171](0171-w10-host-join-probe.md)                          | Wave 10: sampled host single fixed-width inner join probe with grouped-width output copies                 | done     |
| [0172](0172-w11-host-range-filter.md)                        | Wave 11: host same-column numeric range filters with SSE2 mask loops and generated-kernel skip             | done     |
| [0173](0173-w12-host-vector-compare.md)                      | Wave 12: host SSE2 mask loops for single-leaf int32 comparison filter predicates                           | done     |
| [0174](0174-w13-raw-simd-scan.md)                            | Wave 13: SSE2 digit/date parsing, single-pass DEC2 and localized raw scan state                            | done     |
| [0175](0175-w14-raw-tables.md)                               | Wave 14: DEC2 mask tables, compact field types and SSE2 date extraction                                    | done     |
| [0176](0176-w15-raw-dispatch-mem2reg.md)                     | Wave 15: ordered raw field dispatch, safe_end bounds and mem2reg relational kernels                        | done     |
| [0177](0177-w16-cachekernel.md)                              | Wave 16: interleaved direct groups, probe-aware join buckets, host conjunctions, inline short string keys  | done     |
| [0178](0178-w17-joinfilter.md)                               | Wave 17: compact word-bitmap prefilter for sparse host join probes                                         | done     |
| [0179](0179-w18-hotraw-hostprobe.md)                         | Wave 18: unrolled raw hot loops and sparse semi/anti host probes                                           | done     |
| [0180](0180-w19-hostbranchless.md)                           | Wave 19: branchless host filter compaction                                                                 | done     |
| [0186](0186-w22-compact-lazy-vector.md)                      | W22: vectorized compact-lazy row decode and wider compact admission                                        | done     |
| [0188](0188-w24-scan-buffer-lifecycle.md)                    | W24: revert duplicate join path and unify scan buffer lifecycle                                            | done     |
| [0189](0189-capability-layer-and-flow-scan-pool.md)          | Capability reuse layer: flow buddy scan pool and advisor action space                                      | done     |
| [0190](0190-w26-flow-vector-aggregate-bridge.md)             | W26: flow vector/DAG aggregate bridge for full-chain string-key groups                                     | done     |
| [0191](0191-w27-join-predicate-pushdown.md)                  | W27: cross-side OR necessary-condition predicate pushdown across inner joins                               | done     |
| [0192](0192-w28-join-build-prefilter.md)                     | W28: probe-key build-side prefilter for skewed inner joins                                                 | done     |
| [0193](0193-w29-group-state-locality.md)                     | W29: run-local sorted group state and non-temporal dense domain prefetch                                   | done     |
| [0194](0194-w30-probe-heavy-direct-join.md)                  | W30: bounded-domain direct probes for sparse probe-heavy chain and normal joins                            | done     |
| [0195](0195-w31-sorted-stream-merge-join.md)                 | W31: ordered streaming merge joins for sorted unique build keys                                            | done     |
| [0196](0196-w32-sorted-semi-anti-merge.md)                   | W32: ordered streaming merge for sorted semi and anti joins                                                | done     |
| [0197](0197-w33-runtime-join-scan-filter.md)                 | W33: runtime join-key bitmap prefilter pushed into chain raw scans                                         | done     |
| [0198](0198-w34-runtime-filter-skew-guard.md)                | W34: restore 16x skew guard for runtime join scan bitmaps                                                  | done     |
| [0199](0199-w35-runtime-filter-min-build.md)                 | W35: lower runtime join bitmap build floor to 32 rows for tiny filtered builds                             | done     |
| [0200](0200-w36-q17-join-before-group.md)                    | W36: join filtered part keys before grouping to enable q17 runtime bitmap                                  | done     |
| [0201](0201-w37-q21-early-f-order-filter.md)                 | W37: filter lineitem by F orders before both groups                                                        | done     |
| [0202](0202-w38-group-having-fusion.md)                      | W38: fuse single-key sorted group having filter into emitted groups                                        | done     |
| [0203](0203-w40-raw-wide-slices.md)                          | W40: lift 4 GiB raw slice ceiling with 40-bit packed offsets and 64-bit lazy offsets                       | done     |
| [0204](0204-w41-flow-bridge-packed-slice.md)                 | W41: unpack packed raw slices once in flow string group-key bridge                                         | done     |
| [0205](0205-w42-runtime-swar-i32.md)                         | W42: SWAR fixed-width fast path for runtime-filter I32 key parsing                                         | done     |
| [0206](0206-w44-runtime-early-reject.md)                     | W44: early runtime join-key bitmap reject in raw scan with payload slice skip                              | done     |
| [0207](0207-w46-runtime-skip-rejected-macro.md)              | W46: skip payload slice macro work on rejected runtime rows in raw scan                                    | done     |
| [0208](0208-w48-lazy-first-filter.md)                        | W48: keep downstream chain filters lazy in fused scan filter decode                                        | done     |
| [0209](0209-w49-runtime-precheck.md)                         | W49: precheck runtime key field text before storing kept slice                                             | done     |
| [0210](0210-w50-runtime-sse-i32.md)                          | W50: reuse SSE eight-digit conversion in runtime-filter I32 key parsing                                    | done     |
| [0211](0211-w51-runtime-skip-row.md)                         | W51: finish rejected runtime scan rows in a tight cross-chunk delimiter loop                               | done     |
| [0212](0212-w52-static-early-skip.md)                        | W52: evaluate static raw filter field leaves early and reuse tight rejected-row finish                     | done     |
| [0213](0213-w53-merge-left4-branchless.md)                   | W53: branchless four-column left-only sorted merge compaction                                              | done     |
| [0214](0214-w54-static-filter-range.md)                      | W54: precompile static raw filter field checks and skip redundant final filter pass                        | done     |
| [0215](0215-w55-host-only-chain-fix.md)                      | W55: fall back scan-join chains when terminal join is host-only                                            | done     |
| [0216](0216-w56-merge-mixed5.md)                             | W56: branchless five-column mixed sorted merge compaction                                                  | done     |
| [0217](0217-w57-group-distinct-fastpath.md)                  | W57: specialized two-string two-int distinct group path                                                    | done     |
| [0218](0218-w58-group-count-cache.md)                        | W58: cached key-copy lookup for two-string count group                                                     | done     |
| [0219](0219-w59-large-mmap-populate.md)                      | W59: bulk populate large raw mmap mappings                                                                 | done     |
| [0220](0220-w60-merge-left3mixed.md)                         | W60: branchless left-only three-column mixed sorted merge compaction                                       | done     |
| [0221](0221-w61-map-nonblock.md)                             | W61: nonblocking populate for large raw mmap mappings                                                      | done     |
| [0222](0222-w62-explicit-lazy-mmap.md)                       | W62: explicit lazy raw mmap with nondumpable mappings                                                      | done     |
| [0223](0223-w63-anti-pair.md)                                | W63: specialized two-column anti/semi host join compaction                                                 | done     |
| [0224](0224-w64-hash8.md)                                    | W64: exact eight-byte string hash specialization for two-string groups                                     | done     |
| [0225](0225-w65-direct4.md)                                  | W65: direct four-column domain join copy specialization                                                    | done     |
| [0226](0226-w66-group-tag.md)                                | W66: byte tag filter for two-string group slot probing                                                     | done     |
| [0227](0227-w67-buildkey.md)                                 | W67: direct i32 key build loop for domain joins                                                            | done     |
| [0228](0228-w68-semi-bitset.md)                              | W68: bounded bitset membership for dense anti/semi host join                                               | done     |
| [0229](0229-w69-packed-tag.md)                               | W69: packed 8-bit tag and 24-bit group id in group7 slots                                                  | done     |
| [0230](0230-w70-count-tag32.md)                              | W70: compact eight-byte count cache entries with 32-bit tags                                               | done     |
| [0231](0231-w71-buildrun.md)                                 | W71: run-aware direct domain join build loop                                                               | done     |
| [0232](0232-w72-counttight.md)                               | W72: tighten count cache key-copy size and hit guard                                                       | done     |
| [0233](0233-w73-eq32.md)                                     | W73: inline 17..32-byte key equality without libc memcmp                                                   | done     |
| [0234](0234-w74-openopt.md)                                  | W74: hot-loop tuning for eager raw_open_impl scanner                                                       | done     |
| [0235](0235-w75-rawv3.md)                                    | W75: runtime ISA tiering for raw scanner hot loops                                                         | done     |
| [0236](0236-w76-o3.md)                                       | W76: framework-wide O3 build tier for lane pipeline throughput                                             | done     |
| [0237](0237-w77-unroll.md)                                   | W77: unroll-loops default tier for lane loop throughput                                                    | done     |
| [0238](0238-w78-compactstr.md)                               | W78: compact lazy string-slice scanner with fast skip runs                                                 | done     |
| [0239](0239-w79-paralleleager.md)                            | W79: parallel eager raw scanner for large scan nodes                                                       | done     |
| [0240](0240-w80-fairthreads.md)                              | W80: explicit opt-in raw threads and aligned fairness receipts                                             | done     |
| [0241](0241-w81-layouts.md)                                  | W81: dedicated all-active raw tile scanners for common layouts                                             | done     |
| [0242](0242-w82-eagerlayout.md)                              | W82: dedicated eager raw range scanners for common layouts                                                 | done     |
| [0243](0243-w83-compactmix.md)                               | W83: dedicated compact-lazy raw tile scanners for mixed layouts                                            | done     |
| [0244](0244-w84-jitless.md)                                  | W84: host-probe join fast paths and JIT-free plan preparation                                              | done     |
| [0245](0245-w85-filterdate.md)                               | W85: dedicated filtered raw tile scanner for date/decimal layouts                                          | done     |
| [0260](0260-w102-rawscan.md)                                 | W102: paired vector raw scans and row-wise compact last-date scanner                                       | done     |
| [0261](0261-w103-rowscan.md)                                 | W103: fixed-shape raw row scans, paired compact decode, and hoisted host string conjunctions               | done     |
| [0262](0262-w104-broadscan.md)                               | W104: date pair lookup parsing, chunked row newlines, host group prefetch, and dense LIKE compaction       | done     |
| [0263](0263-w105-decode-group.md)                            | W105: lazy decode prefetch, 32-byte delimiter extraction, and host group string-hash reuse                 | done     |
| [0259](0259-w101-hostdnf.md)                                 | W101: host DNF string filters remove filter JIT preparation                                                | done     |
| [0258](0258-w100-g8pack.md)                                  | W100: packed slice identity and deferred count in repeated count groups                                    | done     |
| [0257](0257-w99-g8offset.md)                                 | W99: slice-offset last-group fast path for two-string count groups                                         | done     |
| [0256](0256-w97-grouprefetch.md)                             | W97: software prefetch for two-string distinct group probes                                                | done     |
| [0255](0255-w96-onepass.md)                                  | W96: single-pass sorted dense join run build                                                               | done     |
| [0254](0254-w95-joinadmit.md)                                | W95: admit host join probe for tiny builds and probes                                                      | done     |
| [0253](0253-w94-directruns.md)                               | W94: contiguous run table for sorted dense-domain join                                                     | done     |
| [0252](0252-w93-multijoin.md)                                | W93: streaming host multi-key join removes q20 JIT                                                         | done     |
| [0251](0251-w92-liketail.md)                                 | W92: SSE2 overlapping tail window for LIKE literal search                                                  | done     |
| [0250](0250-w91-likegroup.md)                                | W91: host LIKE aggregate group removes q14 JIT                                                             | done     |
| [0249](0249-w90-strgroup.md)                                 | W90: host string-boolean group expressions remove q12 JIT                                                  | done     |
| [0248](0248-w88-keyedexpr.md)                                | W88: keyed expression groups and compact ship-date scanner                                                 | done     |
| [0247](0247-w87-singledate.md)                               | W87: compact-lazy single-active-DATE raw tile scanner                                                      | done     |
| [0246](0246-w86-hostkernels.md)                              | W86: host filter/group kernels remove LLVM preparation from more plans                                     | done     |
| [0185](0185-advisor-feedback-and-index-bridge.md)            | Advisor v3: train feedback notes and add fidx/pidx domain bridge                                           | done     |
| [0184](0184-advisor-history-and-real-iteration.md)           | Advisor v2: all-history training plus real model-guided measurement loop                                   | done     |
| [0183](0183-optimization-advisor-model.md)                   | Optimization advisor: small learned model from committed wave profiles                                     | done     |
| [0182](0182-w21-hostword-strin.md)                           | Wave 21: vectorized host conjunctions and narrower string filters                                          | done     |
| [0181](0181-w20-strbranchless.md)                            | Wave 20: branchless string filters, padded raw mappings and cached expressions                             | done     |
