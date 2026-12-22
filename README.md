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
- **Honest scope.** `general_sota` is emitted only when all 22 TPC-H query
  shapes are represented with complete semantics under the declared suite
  gates; partial coverage is named `bounded-specialized-suite`.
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
workers with DuckDB threads (1 or 4). The suite compares twenty-two complete TPC-H query shapes at SF1
and SF2: Q1 (multi-aggregate group-by), Q3 (complete three-table join with the
customer `mktsegment` semi-join), Q4 (two-table join with a column-to-column
predicate and EXISTS priority counts), Q5 (six-table ASIA 1994 customer/supplier revenue join via composite order-nation key and dynamic sparse admission), Q6 (selective filter with exact
sum/count), Q7 (six-table France/Germany shipping join with precomputed
supplier-year revenue slices), Q8 (eight-table market-share join with exact
dimension flags and carried-year total/Brazil revenue sums), Q9 (six-table green-part nation-year profit join via 175 exported group keys and exact scale-10000 profit atoms), Q10 (quarter orderdate and
R-returnflag join folded by carried customer key to top-20 revenue), Q11
(parts supplier-value threshold join via dense part build and exact
global fold), Q12 (single-pass MAIL/SHIP indicator SUMs with exported row-local
predicate flag and exact priority line counts), Q13 (customer LEFT OUTER JOIN order-count distribution via dense zero-count sorted-merge groups and deferred COUNT), Q17 (Brand#23/MED BOX correlated-average threshold via derived threshold flag and sparse admission), Q14 (flow total scan by PK/FK join elimination plus one
PROMO-filtered join pass with exact scale-10000 revenue atoms), Q15 (supplier
revenue-view join with exact atoms and max-revenue supplier fold), Q16 (two-table part/partsupp anti-join distinct supplier counts via
dense brand/type/size group keys with carried labels and distinct pair
probe rows), Q21 (correlated EXISTS/NOT EXISTS late-delivery supplier
count via per-order unique-late-supplier closure and carried
supplier-name rank with exact top-100 fold), Q20 (nested forest-part
strict 1994 quantity threshold membership over Canadian suppliers with
carried name/address ranks and distinct qualifying probe keys), Q2
(per-part European BRASS minimum-cost supplier argmin with tie
preservation, carried account-balance cents and packed rank top-100
output), Q18
(dense order-quantity join with three carried attributes and top-100
totalprice fold), Q19 (combined OR join closure via exported part and
row-local flags with one sparse sorted-merge pass; legacy three-branch
mode retained) and Q22 (single-table country/balance/anti-join query via
exported row-local qualification flag and seven country build groups).
Data are AIGFLOW1 compact SoA files exported from
TPC-H SF1 (6,001,215 lineitem rows) and SF2 (11,997,996 rows); Q3/Q4/Q5/Q13/Q17, Q7, Q8, Q10, Q11, Q12, Q14,
Q15, Q16, Q18, Q19, Q20, Q21, Q22 and Q9 also use encoded
orders/customer, part or supplier tables; Q22 keeps raw customer/orders
mirrors, Q9 keeps raw six-table
part/supplier/lineitem/partsupp/orders/nation mirrors, Q16 keeps raw
part/supplier/partsupp mirrors, Q21 keeps raw
lineitem/orders/supplier/nation mirrors, Q20 keeps raw
part/supplier/nation/partsupp/lineitem mirrors and Q2 keeps raw
part/supplier/nation/region/partsupp mirrors for the standard SQL
oracle. Both engines exclude loading,
parsing, compilation, oracle and warmup from query timing; DuckDB SQL
dispatch/fetch and ai-gen batch orchestration are included.

| Query   | Scale | Threads | ai-gen median | DuckDB 2.0.1 | ai-gen / DuckDB | speedup  | receipts                                                             |
| ------- | ----- | ------: | ------------: | -----------: | --------------: | -------: | -------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.843 ms      | 246.488 ms   | 0.023706        | 42.18x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.614 ms     | 493.456 ms   | 0.023536        | 42.49x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q1-sf2.json`         |
| Q3 full | SF1   | 1       | 8.865 ms      | 50.038 ms    | 0.177169        | 5.64x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q3-full-sf1.json`    |
| Q3 full | SF2   | 1       | 17.625 ms     | 98.764 ms    | 0.178453        | 5.60x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q3-full-sf2.json`    |
| Q3 full | SF1   | 4       | 2.800 ms      | 20.630 ms    | 0.135712        | 7.37x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 4       | 5.490 ms      | 37.547 ms    | 0.146218        | 6.84x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.185 ms      | 36.896 ms    | 0.140529        | 7.12x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.987 ms     | 71.844 ms    | 0.152930        | 6.54x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.528 ms      | 54.989 ms    | 0.064161        | 15.59x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.311 ms      | 105.914 ms   | 0.078465        | 12.74x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.948 ms      | 23.982 ms    | 0.122932        | 8.13x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 6.058 ms      | 46.753 ms    | 0.129565        | 7.72x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.425 ms      | 55.257 ms    | 0.116268        | 8.60x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 14.519 ms     | 105.266 ms   | 0.137925        | 7.25x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.252 ms      | 47.309 ms    | 0.132161        | 7.57x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.565 ms     | 88.601 ms    | 0.141818        | 7.05x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.699 ms      | 177.008 ms   | 0.054792        | 18.25x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.566 ms     | 382.088 ms   | 0.051208        | 19.53x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.876 ms      | 133.079 ms   | 0.051668        | 19.35x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.261 ms     | 324.498 ms   | 0.037784        | 26.47x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.750 ms      | 11.732 ms    | 0.234386        | 4.27x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.782 ms      | 16.728 ms    | 0.405425        | 2.47x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.601 ms     | 119.351 ms   | 0.130714        | 7.65x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.725 ms     | 237.004 ms   | 0.146517        | 6.83x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.539 ms      | 178.736 ms   | 0.019799        | 50.51x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.038 ms      | 380.618 ms   | 0.018492        | 54.08x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q13-sf2.json`        |
| Q17     | SF1   | 1       | 1.780 ms      | 50.035 ms    | 0.035576        | 28.11x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.228 ms      | 98.453 ms    | 0.053096        | 18.83x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q17-sf2.json`        |
| Q14     | SF1   | 1       | 7.422 ms      | 35.940 ms    | 0.206516        | 4.84x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.629 ms     | 74.049 ms    | 0.211057        | 4.74x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.224 ms     | 42.434 ms    | 0.240927        | 4.15x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 19.684 ms     | 82.926 ms    | 0.237366        | 4.21x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.438 ms      | 58.807 ms    | 0.007454        | 134.16x  | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.677 ms      | 98.114 ms    | 0.006899        | 144.95x  | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q16-sf2.json`        |
| Q21     | SF1   | 1       | 0.018 ms      | 139.965 ms   | 0.000132        | 7566.50x | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.037 ms      | 278.154 ms   | 0.000134        | 7482.70x | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q21-sf2.json`        |
| Q20     | SF1   | 1       | 0.011 ms      | 49.408 ms    | 0.000217        | 4605.12x | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.020 ms      | 100.746 ms   | 0.000203        | 4932.02x | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q20-sf2.json`        |
| Q2      | SF1   | 1       | 0.011 ms      | 12.673 ms    | 0.000905        | 1104.58x | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.022 ms      | 19.028 ms    | 0.001164        | 859.06x  | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q2-sf2.json`         |
| Q18     | SF1   | 1       | 33.832 ms     | 193.036 ms   | 0.175261        | 5.71x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.758 ms     | 420.887 ms   | 0.160989        | 6.21x    | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.571 ms      | 114.260 ms   | 0.022503        | 44.44x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.306 ms      | 224.930 ms   | 0.023590        | 42.39x   | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q19-sf2.json`        |
| Q22     | SF1   | 1       | 0.170 ms      | 29.534 ms    | 0.005760        | 173.60x  | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.358 ms      | 54.232 ms    | 0.006593        | 151.67x  | `docs/receipts/tpch-suite-q2-2026-12-22/compare-q22-sf2.json`        |

`scripts/auto_plan.py --suite docs/receipts/tpch-suite-q2-2026-12-22/manifest.json`
validates all 46 receipts, finds zero unresolved items and a matching
source digest (`c53ff927ff0b820bd0a27002dda3bb909e1e2f3a670d3f38bf294a8b80ddc3fd`),
and computes a geometric-mean ratio of 0.034731 (28.79x) with 46 wins and
worst case 0.405425. Complete queries are
`[q1, q10, q11, q12, q13, q14, q15, q16, q17, q18, q19, q2, q20, q21, q22, q3, q4, q5, q6, q7, q8, q9]`; the verdict is
**general-tpch-sota** (22 of 22 queries, general_sota=true); next action is `optimize_or_measure`.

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
| Q6 SF1   | 28.325 ms                 | 127.280 ms    | 121.370 ms          | 0.233378       | 4.4936        |
| Q6 SF2   | 56.627 ms                 | 254.099 ms    | 222.331 ms          | 0.254695       | 4.4873        |

Both 0135 refresh receipts are quiet-eligible and exact against DuckDB
(`docs/receipts/parquet-q2-refresh-2026-12-22/`). Predicate pages are
literal-heavy and stay on the fast literal path; plan eligibility is a
page-feature decision (tag density, literal-length cap, payload width).
Selective price materialization (dependency closure 117-183 ms vs 15.1 ms full
plan), 8-byte short-op copy (34.3-36.9 ms) and exact plan copies (17.8 vs
15.2 ms) were measured and reverted (feedback 0108/0109). This slice is
plan-driven, not unmodified SQL text parsing, and does not change the 22-of-22 complete coverage statement.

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
sparse-clear Snappy profiles lost to the sequential 128 KiB clear; 0135
refreshes the same behavior at the q2 digest:

| Scenario | plain snappy          | adaptive snappy       | mixed turbo JIT       | mixed turbo scalar    | adaptive raw          | DuckDB COPY             | JIT / DuckDB time | bytes ratio |
| -------- | --------------------: | --------------------: | --------------------: | --------------------: | --------------------: | ----------------------: | ----------------: | ----------: |
| SF1      | 407.5 ms / 75.991 MB  | 187.6 ms / 51.533 MB  | 122.1 ms / 53.301 MB  | 137.7 ms / 53.301 MB  | 74.6 ms / 65.017 MB   | 446.733 ms / 51.860 MB  | 0.273359          | 1.027783    |
| SF2      | 818.2 ms / 151.925 MB | 384.4 ms / 103.027 MB | 254.4 ms / 106.565 MB | 283.1 ms / 106.565 MB | 164.2 ms / 129.986 MB | 901.919 ms / 103.683 MB | 0.284028          | 1.027797    |

The eight-candidate grid also keeps `adaptive_mixed` (skip 32),
`adaptive_mixed_fast` (skip 64) and `adaptive_mixed_max` (skip 128). Both
scales used 3 paired rounds (24 candidate writes) to keep shared-host writeback
inside the whole-host quiet gate. Auto-plan rejects plain, raw and max under
the declared 5% byte budget (SF1 limit 54.109 MB against 51.533 MB minimum)
and carries `adaptive_mixed_turbo`; both 0135 comparison receipts are
quiet-eligible and exact against DuckDB readback
(`docs/receipts/parquet-q2-refresh-2026-12-22/`). Grid JIT turbo is
11.3%/10.1% faster than scalar at identical bytes while staying 2.8% above
DuckDB bytes inside the budget. Timed ai-gen starts from preloaded compact
columns and includes dictionary build, per-column codec policy,
width-specialized native/scalar page encoding, Snappy compression and buffered
file write/close; JIT compile, probe, startup, load, warmup and readback
verification are excluded, and DuckDB COPY times in-memory scan, encode,
compression and file write.

### Dynamic plan and implementation

There is no universal winner. The generator specializes on admitted plan and
data properties, and the harness measures candidates before selecting them:

| Component             | What is specialized                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | Evidence                          |
| --------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------- |
| flow accumulators     | direct, masked, packed and vector strategies measured per query and scale; present groups, vector width packing and split reduction                                                                                                                                                                                                                                                                                                                                                                                          | 0055-0062                         |
| join admission        | sorted merge for ordered keys with parallel key-range merge; hash fallback selectable by env                                                                                                                                                                                                                                                                                                                                                                                                                                 | 0068, 0073, 0074                  |
| join masks            | branchless 32-row build mask, match-run/skip-run vector masks, host-native codegen, block-buffered pass aggregation, dense no-clear output; sparse skip width by predicate count/RHS                                                                                                                                                                                                                                                                                                                                         | 0075, 0077-0085, 0113, 0114, 0117 |
| sorted-merge accum    | group-local sums/counts promoted to SSA registers, match-loop unroll clamp, shape/data admission                                                                                                                                                                                                                                                                                                                                                                                                                             | 0124                              |
| per-case admission    | Q5 sparse skip-block16 at 3% build selectivity vs Q13 dense skip/match masks with deferred COUNT at 100% build selectivity                                                                                                                                                                                                                                                                                                                                                                                                   | 0125, 0126                        |
| predicate flag        | row-local predicate closure exported as i32; Q9/Q12/Q17/Q19/Q22 fold predicates into flags with per-case sparse/dense admission; block32 scalar to block16 native+match_mask                                                                                                                                                                                                                                                                                                                                                 | 0127, 0129                        |
| join runtime filters  | dense-domain bitmap for fitting key ranges; granule filter admitted only for narrow/clustered keys; blocked bloom fallback                                                                                                                                                                                                                                                                                                                                                                                                   | 0066, 0070, 0071                  |
| full three-table Q3   | dense customer `mktsegment` semi-join membership, SIMD semi mask, merge-mask matrix, SSE2 bitset packing, skip-block and prefetch policies                                                                                                                                                                                                                                                                                                                                                                                   | 0088-0100, 0102                   |
| multi-table shape     | column-to-column predicates, RHS scalar lowering, Q4/Q15 folds, Q5 composite order-nation key, Q7 revenue slices, Q8 dimension flags, Q10 carried-customer top-20, Q11 global threshold fold, Q12 indicators and row-local predicate flag, Q13 zero-count distribution, Q14 PK/FK, Q18 dense three-carried top-100, Q19 combined OR closure, Q22 country/anti-join closure, Q9 nation-year exact atoms, Q16 distinct-pair count, Q21 late-closure top-100 count, Q20 threshold-closure membership, Q2 argmin-closure top-100 | 0102, 0110-0135                   |
| optimization patterns | declarative per-case rules in `scripts/optimization_patterns.py`; auto-plan emits matches and hypotheses separately from measured candidates; tla-ts models check admission diversity and Q16/Q21/Q20/Q2 closure                                                                                                                                                                                                                                                                                                             | 0132-0135                         |
| composite group       | Q9 export ranks 25 nations and 7 order years into 175 composite group keys with exact scale-10000 profit atoms for one generic sorted-merge SUM pass                                                                                                                                                                                                                                                                                                                                                                         | 0131                              |
| module boundary       | auto-bench collects raw workload and perf hardware facts; auto-plan normalizes models, enforces margin/quiet/source gates and emits optimize-or-extend `next_action`                                                                                                                                                                                                                                                                                                                                                         | 0130                              |
| Parquet read path     | feature probe selects fused dictionary mask JIT or eager compact+flow; admitted fast Snappy, compiled op plans, mapped JIT RLE feature decoders, feature scan                                                                                                                                                                                                                                                                                                                                                                | 0103-0106, 0109                   |
| Parquet write path    | dictionary/plain grid under 5% byte budget; per-column codec policy, 1<<16 fragment Snappy, skip profiles, typed direct-source dictionaries and JIT encode lane                                                                                                                                                                                                                                                                                                                                                              | 0104-0108                         |
| input allocator       | default `fread_huge`; `mmap_ro` wins load/startup but loses Q6 query; buddy loses on single large input                                                                                                                                                                                                                                                                                                                                                                                                                      | 0060                              |

Earlier rounds, rejected candidates and measurements remain in `feedback/`
0001-0135; archived receipts stay under `docs/receipts/`. The multi-table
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
- `include/aigen_autobench_metrics.h` and bench receipts own workload feature
  and perf hardware metric collection; compare receipts carry raw `workload`
  and `hardware` facts, and `scripts/auto_plan.py` normalizes those facts into
  cost/cycle models and emits `next_action` (optimize or `extend_coverage`).
- `scripts/optimization_patterns.py` stores declarative per-case rules over
  normalized auto-bench facts; matches stay hypotheses until paired
  measurement, and `docs/models/optimization-admission`,
  `docs/models/q16-distinct`, `docs/models/q21-late-closure`,
  `docs/models/q20-threshold-closure` plus `docs/models/q2-argmin-closure`
  are bounded tla-ts checked models.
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
python3 scripts/auto_plan.py --suite docs/receipts/tpch-suite-q2-2026-12-22/manifest.json \
  --out docs/receipts/tpch-suite-q2-2026-12-22/plan-suite.json
```

Dataset format is documented in [docs/flow-pipeline.md](docs/flow-pipeline.md);
the older join dataset format remains in [docs/dataset-format.md](docs/dataset-format.md).

## Gates

| Gate               | Command                        | What it proves                                                                                                                         |
| ------------------ | ------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------- |
| C core and loaders | `make test`                    | flow/join/Q6/Parquet plans, exact oracles, malformed input and allocator ownership                                                     |
| Fil-C core         | `make test-filc`               | allocator, data/plan and Parquet reader tests pass under Fil-C                                                                         |
| Memory safety      | `make test-asan`               | ASan + UBSan over flow/join/Q6/Parquet kernels, allocator and generated tests                                                          |
| Flow JIT lane      | `make test-lane`               | all ten strategies, mutation replay and 300 randomized generic/native lanes                                                            |
| Flow tools         | `make test-flow-tools`         | auto-plan receipts, unquiet refusal and comparison tool contracts                                                                      |
| Parquet tools      | `make test-parquet-tools`      | two-row-group read, write roundtrip, DuckDB readback and receipt contracts                                                             |
| Suite tools        | `make test-suite-tools`        | Q2/Q3/Q4/Q5/Q7/Q8/Q9/Q10/Q11/Q12/Q13/Q15/Q16/Q18/Q19/Q20/Q21/Q22 comparison guards and auto-plan suite source/host/coverage/SOTA gates |
| Join policy        | `make check-policy`            | adaptive join policy matches deciding scale receipts                                                                                   |
| Documentation      | `make lint-docs`               | all docs and feedback notes pass md-lint                                                                                               |
| Public tree        | `scripts/check-public-tree.py` | tracked tree contains no private paths or artifacts                                                                                    |
| Formal models      | `docs/models/`                 | bounded TLA+/TLC group, allocator and optimization/Q2/Q16/Q20/Q21 closure invariants with mutations                                    |

Historical details of earlier single-table, join, Q6-encoded, Q4, Q10, Q12,
Q2, Q11, Q14, Q15, Q16, Q18, Q19, Q20, Q21, Q22, Q9 and Parquet milestones are preserved in `feedback/0001`-`0135`
and `docs/receipts/`.
