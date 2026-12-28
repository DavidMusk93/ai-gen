# Full-chain optimization framework

The native relational engine uses one repeatable loop instead of ad-hoc
hotspot patches. Every round starts from normalized node profiles and selects
policy decisions through declarative rules.

Implementation is generic and admission comes only from exact paired
receipts.

Query names are never rule inputs. Rules operate on execution facts such as
row counts, node-time shares, sortedness probes, bucket sizes and selection
use; query and scale labels are attached only after matching for reporting.

## Components

| Component                                              | Purpose                                                                                                                                                                                                                                                                                                                                                                              |
| ------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c` | Pure decisions for group domain buckets/direct slots, host group routing, top-N heap, scan/filter, fan-out, operator-stream, join order, lazy, raw-predicate and sampled host-join-probe admission                                                                                                                                                                                   |
| `include/aigen_raw.h`, `src/aigen_raw.c`               | Streaming tile reader with strict validation, skip/lazy masks, compact lazy row offsets, raw filter row scanning, SSE2 range-validated digit conversion, ordered field dispatch, one `safe_end` pointer bound, 4..8 byte table-driven DEC2 dot compaction, compact skip-sentinel field types, SSE2 ten-byte date extraction, localized scan state and scalar/SWAR fallbacks          |
| `include/aigen_rel_profile.h`, `src/aigen_rel_lane.c`  | Opt-in node profile API, deferred chains, scan fan-out, joined scan probes, liveness, lazy payload, adaptive compact lazy offsets, raw predicate eligibility/admission facts, dense-domain direct joins/groups, typed host group kernels, host join-build kernels and sampled host join probes                                                                                       |
| `include/aigen_rel_host.h`, `src/aigen_rel_host.c`     | Typed host filter kernels for single-column numeric/string comparisons, top-level LIKE, same-column numeric/date range pairs and single-leaf int32 comparisons with SSE2 mask loops, plus host project kernels for columns, constants, substrings and numeric expressions                                                                                                            |
| `src/aigen_rel_codegen.c`                              | Generated group/join kernels accept persistent `out_rows` offsets and sorted `group_last` state across tiles, and run under a `function(mem2reg)` JIT pipeline so loop allocas become SSA values; host-owned join builds, sparse-match host join probes, host groups (multi-key/string and single numeric-key), host scalar/range filters and host projects skip generated functions |
| `src/aigen_rel_bench.c`                                | `AIGEN_REL_PROFILE_OUT` writes node telemetry after the timed window                                                                                                                                                                                                                                                                                                                 |
| `scripts/fullchain_profile.py`                         | Runs a case manifest, keeps oracle-verified bench timings, writes `profile-suite.json`                                                                                                                                                                                                                                                                                               |
| `scripts/fullchain_opt.py`                             | Normalizes profile facts, matches the rule catalog and writes ranked candidate hypotheses                                                                                                                                                                                                                                                                                            |
| `tests/test_fullchain_opt.py`                          | Verifies query-identity independence, deterministic ranking, policy regimes and admission gates                                                                                                                                                                                                                                                                                      |
| `tests/test_rel.c`                                     | Verifies policy decisions, host scalar/range/vector filter and project compilation/application, stable bounded-heap top-N ordering and ranked full-sort stability                                                                                                                                                                                                                    |

## Policy layer

Policy functions receive normalized facts and return decisions, never query
names. Current defaults:

| Decision          | Rule                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Evidence                                |
| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------- |
| Group mode        | Host monotonicity probe on a single integer key selects hash-free sequential groups                                                                                                                                                                                                                                                                                                                                                                                                                   | Q18/Q21 sorted group rounds             |
| Group buckets     | `1.25x` input rows, or smaller `1.5x` bounded integer key domain when it is below row count                                                                                                                                                                                                                                                                                                                                                                                                           | Dense key domain group round            |
| Group direct      | Single integer/date key with at least 1024 rows, non-zero span `<= input_rows` and `<= 4M` maps key-min directly to group slots without hashing                                                                                                                                                                                                                                                                                                                                                       | W3 dense group round                    |
| Host group        | Column-key groups run on typed host kernels: multi-key/string hash/sorted loops plus single numeric-key dense-direct, sorted and hash loops with column COUNT/SUM/MIN/MAX; dense reused direct SUM+COUNT and COUNT domains use one interleaved cell per key with lookahead prefetch and first-seen compaction; generated group functions are skipped                                                                                                                                                  | W3/W4/W8/W16 host group waves           |
| Join buckets      | `2x` build rows only when probes exceed twice the build; otherwise `1.25x`; dense single integer key domains with build dominance use direct arrays                                                                                                                                                                                                                                                                                                                                                   | Q16/Q9/Q7/W16 join round                |
| Host join only    | Single integer/date key join with semi/anti build-side join uses host dense/hash join and skips JIT join kernels                                                                                                                                                                                                                                                                                                                                                                                      | Q16 compile-budget wave                 |
| Host join build   | Single fixed-width column join key on the normal build side uses a host hash build with the generated probe layout and skips the generated build function; swapped semi/anti build sides keep generated build kernels                                                                                                                                                                                                                                                                                 | W4 host join-build wave                 |
| Host join probe   | Single fixed-width numeric/date key inner, semi and anti joins sample up to 256 probe rows; matched rows `<= 1/3` run a host hash-probe kernel with width-grouped output copies and a compact 64-bit word bitmap for sparse build rows; while higher-match probes keep generated JIT probes                                                                                                                                                                                                           | W10/W17/W18 host join probe waves       |
| Top-N mode        | Bounded heap when `limit <= 1024` and `rows >= 4 * limit`; otherwise full stable sort. Full sort caches numeric keys, ranks string keys by lexicographic content and stable radix-sorts cached rows.                                                                                                                                                                                                                                                                                                  | W5 top-N rank round                     |
| Host filter       | Single-column numeric/string comparison (EQ/NE/prefix/suffix), top-level LIKE, same-column numeric/date range pairs and top-level AND conjunctions of int32/date comparisons with string EQ/IN leaves run on typed host loops; int32 scalar comparisons, range pairs and conjunction numeric masks use SSE2, with string leaves restricted to surviving lanes and branchless slot-store compaction; other compound predicates stay on generated kernels                                               | W5/W6/W11/W12/W16/W19 host filter waves |
| Host project      | Column, constant, substring and numeric-expression projections run on typed host column loops and skip generated project kernels                                                                                                                                                                                                                                                                                                                                                                      | W6 host project round                   |
| Raw numeric parse | 1..8 ASCII digit integers and 4..8 byte two-fraction decimals validate and convert eight aligned bytes in one SSE2 pass; ordered field branches replace the type switch, one `safe_end` pointer bounds eight-byte loads, DEC2 uses whole-byte mask and alignment shift tables, field types are one byte with a skip sentinel, and ten-byte dates validate and extract year/month/day in SSE2 with SWAR fallback; tile/open scan hot state stays local and malformed/wide fields keep scalar fallbacks | W7/W13/W14/W15/W18 raw parse waves      |
| JIT pipeline      | Generated relational kernels keep `opt_level=0` and run only `function(mem2reg)` so loop allocas become SSA values at small preparation cost; host kernels and full O1-O3 pipelines keep their existing routing                                                                                                                                                                                                                                                                                       | W15 raw dispatch and mem2reg wave       |
| Fusion mode       | Tiled scan/filter when sample rows `>= 64` and passing rows `<= 50%`; decline otherwise                                                                                                                                                                                                                                                                                                                                                                                                               | Q6/Q10/Q12/Q14/Q19 fusion round         |
| Operator stream   | Chain scan -> filter* -> group/join probe admitted with `>= 3` columns and high-pass sample or `>= 12 MiB` dense output                                                                                                                                                                                                                                                                                                                                                                               | Q1/Q3/Q10/Q18 operator fusion round     |
| Lazy payload      | After a `<= 50%` sample, defer non-predicate numeric payload columns and decode only selected rows                                                                                                                                                                                                                                                                                                                                                                                                    | Q10/Q14/Q15/Q19 lazy payload round      |
| Lazy compact      | Low-selectivity lazy scans (`<= 12.5%` sample) store row offsets instead of per-row slices and decode selected fields in one mapped-text pass; higher-selectivity scans keep slice lazy                                                                                                                                                                                                                                                                                                               | W9 compact lazy offsets wave            |
| Raw predicate     | Flat numeric/date constant conjunction over `>= 2` predicate columns and `<= 50%` sample filters raw fields before typed decode                                                                                                                                                                                                                                                                                                                                                                       | Q6 raw-domain pushdown round            |
| Fan-out           | Multi-consumer scan with at least two group branches and row bound `>= 2048` streams one tile parse across branches                                                                                                                                                                                                                                                                                                                                                                                   | Q21 multi-consumer fan-out round        |
| Liveness          | Backward node liveness marks unobserved scan columns dead and skips raw storage/parsing for them                                                                                                                                                                                                                                                                                                                                                                                                      | Q18 dead-column projection round        |
| Join stream       | Semi/anti chain streams the side with the larger raw row bound and builds on the materialized other side                                                                                                                                                                                                                                                                                                                                                                                              | Q4 semi-join build-swap round           |
| String filter     | Pattern shape routes LIKE to word/affix or sampled-anchor buffer scan; exact check always follows                                                                                                                                                                                                                                                                                                                                                                                                     | Q13 string search round                 |
| String hash       | `aigen_rel_hash_bytes` hashes 8/4/2/1-byte chunks word-wise with length mixing instead of a per-byte multiply chain; generated group kernels with at most two keys inline one-byte hash/equality with scalar host-call fallback                                                                                                                                                                                                                                                                       | W2/W16 string hash waves                |
| Boolean logic     | Short-circuit AND/OR only when both sides carry string operands and the OR is not a leaf string-IN list; numeric boolean chains stay branchless                                                                                                                                                                                                                                                                                                                                                       | W2 q19 predicate routing wave           |

## Rule catalog

| Rule                                 | Kind      | Fact condition                                                                                                                | Action                                                                       |
| ------------------------------------ | --------- | ----------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| `source_tiled_scan_filter_fusion`    | candidate | scan+filter share `>= 0.45`, rows `>= 1e6`, filter share `>= 0.02`, no fused or streamed rows                                 | Consider tiled scan/filter fusion so rejected rows never materialize columns |
| `scan_tiled_operator_fusion`         | candidate | scan share `>= 0.45`, rows `>= 1e6`, streamed rows `== 0`, fused filters or filter share `< 0.02`                             | Consider streaming tiles directly into downstream operators                  |
| `scan_multi_consumer_fusion`         | candidate | scan share `>= 0.45`, rows `>= 1e6`, multi-consumer rows `> 0`, fan-out rows `== 0`                                           | Consider sharing one raw parse across branch pipelines                       |
| `scan_raw_predicate_pushdown`        | candidate | scan share `>= 0.45`, rows `>= 1e6`, no raw rows, raw-eligible multi-column node, selective fused or stream filter (`<= 50%`) | Consider raw-domain predicate filtering before typed decoding                |
| `scan_payload_late_materialization`  | candidate | scan share `>= 0.45`, rows `>= 1e6`, no lazy/raw rows, selective fused or stream filter (`<= 50%`)                            | Consider deferring payload decode until after selection                      |
| `filter_string_like_kernel`          | candidate | filter share `>= 0.25`, selection output present, no string kernel or short-circuit rows                                      | Consider pattern-shaped string kernels or short-circuit routing              |
| `group_compact_state_layout`         | candidate | `group_share >= 0.12`, hash share `>= 0.5`, max input rows `>= 1e5`, domain/host rows below hash rows                         | Consider compact group state / key-domain layout                             |
| `small_build_domain_probe`           | candidate | join share `>= 0.05`, probe/build `>= 4`, probe rows `>= 1e6`                                                                 | Consider dense small build domain and direct probe                           |
| `join_build_probe_layout`            | candidate | join share `>= 0.08`, build-heavy join                                                                                        | Consider columnar build/probe kernel layout                                  |
| `topn_bounded_heap`                  | candidate | full sort with small limit                                                                                                    | Admit bounded heap selection                                                 |
| `codegen_compile_budget`             | candidate | compile share `>= 0.10`                                                                                                       | Consider template sharing or selective optimization gates                    |
| `shared_selection_filter`            | regime    | filter selection output present                                                                                               | Record shared-buffer regime                                                  |
| `scan_filter_fused`                  | regime    | fused filter rows present                                                                                                     | Record tiled scan/filter fusion regime                                       |
| `scan_tiled_operator_fused`          | regime    | tiled operator-stream scan rows present                                                                                       | Record tiled scan-to-operator streaming regime                               |
| `scan_raw_predicate_fused`           | regime    | raw predicate scan rows present                                                                                               | Record raw-domain predicate pushdown regime                                  |
| `scan_lazy_payload_fused`            | regime    | lazy payload scan rows present                                                                                                | Record lazy payload materialization regime                                   |
| `scan_lazy_compact_offsets`          | regime    | compact lazy scan nodes `> 0`                                                                                                 | Record compact lazy row-offset materialization regime                        |
| `scan_fanout_fused`                  | regime    | fan-out scan rows present                                                                                                     | Record multi-consumer scan fan-out regime                                    |
| `scan_dead_column_pruned`            | regime    | dead-column scan rows present                                                                                                 | Record scan liveness projection regime                                       |
| `scan_join_build_swapped`            | regime    | swapped semi/anti join probe rows present                                                                                     | Record streamed semi/anti join build-swap regime                             |
| `sorted_group_sequential`            | regime    | sorted group rows present                                                                                                     | Record hash-free group regime                                                |
| `group_dense_domain_routed`          | regime    | group domain nodes `> 0`                                                                                                      | Record dense-domain direct group slot regime                                 |
| `group_host_kernel_routed`           | regime    | group host nodes `> 0`                                                                                                        | Record host column-key group kernel regime                                   |
| `bounded_topk_heap_admitted`         | regime    | heap-mode top-N rows present                                                                                                  | Record heap regime                                                           |
| `probe_heavy_join_buckets`           | regime    | probe/build `>= 4`                                                                                                            | Record wide-bucket join regime                                               |
| `join_dense_domain_probed`           | regime    | profile join domain nodes `> 0`                                                                                               | Record dense-domain direct join regime                                       |
| `join_host_probe_routed`             | regime    | profile host join probe nodes `> 0`                                                                                           | Record sampled host join probe regime                                        |
| `string_like_kernel_routed`          | regime    | string kernel filter rows present                                                                                             | Record pattern-shaped string filter regime                                   |
| `filter_string_short_circuit_routed` | regime    | short-circuit string filter rows present                                                                                      | Record cost-gated boolean short-circuit filter regime                        |
| `filter_host_range_routed`           | regime    | profile host range filter nodes `> 0`                                                                                         | Record host same-column numeric range filter regime                          |
| `filter_host_compare_simd_routed`    | regime    | profile host compare SIMD nodes `> 0`                                                                                         | Record host SSE2 scalar comparison filter regime                             |

Candidate hypotheses are not promotion decisions. They carry facts, a score
and a disposition status; the next round must implement a generic mechanism
and pass the paired admission gates before a rule becomes a recorded regime.

The plan emits a `rule_dispositions` registry and a `closure` block
(`terminal`, `registry_complete`, `matched_rules`, `open_rules`).

Every catalog candidate rule has a terminal disposition, so a fully
classified profile reports `next_action=hold_or_extend_measurement`.
Adding an unclassified rule reopens `next_action=measure_candidate`.

## Long-cycle loop

1. Collect `profile-suite.json` from a case manifest using
   `scripts/fullchain_profile.py`; the bench still checks the C reference
   oracle before timing.
2. Normalize node facts with `fullchain_opt.py` and rank candidate
   hypotheses; use `--receipts` to attach paired ratios. Fused scan/filter
   rows, adaptive compact lazy offsets, sampled host join probes, host range/compare SIMD filters and modes are recorded as regimes so
   implemented levers leave the candidate set.
3. Choose the highest-value generic lever, add or extend a policy decision
   and unit tests, and keep query-name branches out of `src/`.
4. Run paired full-chain receipts, exact oracle checks, quiet-core gates and
   regression comparison for all 22 queries at SF1/SF2.
5. Refresh encoded suite and Parquet receipts at the new source digest.
6. Record a feedback note, update regimes, and rerun the profile loop until
   only measured regimes or genuinely unprofiled gaps remain.

## Admission gates

- Same raw input bytes and standard SQL semantics; no pre-closed inputs.
- Exact answer digest against the C reference and DuckDB oracle.
- Quiet host and core before and after each paired round.
- Eleven alternating paired rounds with the declared relMAD gate.
- Source digest and binary hash bound to every receipt.
- Generic mechanism validated by unit and differential tests; no query names
  in rule predicates.
- `code-lint`, `mr-lint`, `nmem-lint`, `make test`, lane tests and docs gates
  must pass before merge.

## Commands

```bash
cat > .tmp/fullchain-cases.json <<'JSON'
{"cases": [{"query": "q6", "scale": "sf2", "raw_dir": "/path/to/q6"}]}
JSON
python3 scripts/fullchain_profile.py --cases .tmp/fullchain-cases.json \
  --out .tmp/fullchain-profile --bench build/aigen_rel_bench
python3 scripts/fullchain_opt.py \
  --profile-suite .tmp/fullchain-profile/profile-suite.json \
  --receipts docs/receipts/native-fullchain-rawtables-2026-12-27 \
  --out .tmp/fullchain-plan.json
```

## Evidence and extension

The framework demo profile covers all 22 TPC-H queries at SF2 under
`docs/receipts/fullchain-opt-rawtables-2026-12-27/profile-suite.json`; the
corresponding ranked plan is `plan.json` in the same directory.

To add a new optimization rule, add a generic fact, a declarative
`when`/`score` entry in `scripts/fullchain_opt.py`, and a unit test that
renaming query and scale does not change the match.

To add a new runtime choice, extend `aigen_rel_policy.h`, record its mode in
the profile node, and test both branches against the reference runner.

Profiles are opt-in single-run node timings, not hardware counters; candidate
scores rank investigation order, not measured speedups. Only paired receipts
can accept or reject a change.
