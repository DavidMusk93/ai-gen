---
id: "0193"
title: "W29: run-local sorted group state and non-temporal dense domain prefetch"
status: done
priority: P0
area: [fullchain, group, cache, prefetch, host-kernel]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Keep sorted single-key group aggregates in registers with one flush per key change and prefetch future dense-domain cells with non-temporal hints, reducing dependent output traffic and L2/L3 cache pollution."
compat: "Exact oracle, first-seen group output order, filter selection mapping, aggregate overflow semantics and policy/profile schema stay unchanged; unsorted, sparse, string and expression group shapes keep existing paths."
---

# W29: run-local sorted group state and non-temporal dense domain prefetch

## Summary

- Host single numeric-key sorted kernels in `src/aigen_rel_lane.c` now keep the
  active group's SUM, MIN/MAX or COUNT+MIN/MAX state in local registers and
  write the output row once when the key changes instead of loading and storing
  output arrays for every input row.
- Dense direct SUM+COUNT and COUNT-only accumulators prefetch future domain
  cells at distance 16 with non-temporal locality (`__builtin_prefetch(..., 1,
  0)`), reducing L2/L3 pollution from repeated random cell lookups.
- Added filtered sorted MIN/MAX, filtered sorted SUM and dense count-only
  fixtures in `tests/test_rel_kernel.c`; exact oracle covers all 44 TPC-H raw
  mirrors.
- Microbenchmark on 12M sorted single-key group rows with TPC-H-like run
  lengths confirmed the mechanism: MIN/MAX `16.8 -> 13.5 ms` (`-19.6%`),
  COUNT+MIN/MAX `22.4 -> 14.9 ms` (`-33.5%`), SUM `16.9 -> 16.2 ms`; dense
  SUM+COUNT prefetch locality `74.8 -> 68.5 ms` (`-8.4%`) at distance 16.
- Alternating paired runs, core 31, 11 rounds per scale, exact oracle verified
  on all timed runs; receipt under
  `docs/receipts/sf1-group-state-locality-2026-12-29/paired-ab.json`:
  q21 SF1 execute `299.6 -> 287.6 ms` (`+2.75%`, total `+4.10%`), q21 SF2
  execute `660.4 -> 612.1 ms` (`+6.63%`, total `+6.85%`). q17 dense-direct
  prefetch stayed near-neutral on the shared host (SF1 `+0.40%`, SF2
  `-0.62%`), with the dense loop improvement isolated in the microbench below.

## Geometry

```text
+------------------------------------------------------+
| layer: sorted host group scan                        |
| active group sum/min/max/count in local registers    |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: key-change flush                              |
| write completed row once and open next group id      |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| layer: dense direct domain prefetch                  |
| distance-16 non-temporal cell hint for future keys   |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------- | ----------------- | ------------------: | ------------: |
| q17   | sf1   | dense prefetch | 176.1 -> 174.2 ms | +0.40%              | -1.04%        |
| q17   | sf2   | dense prefetch | 393.9 -> 396.4 ms | -0.62%              | -0.98%        |
| q21   | sf1   | sorted group   | 299.6 -> 287.6 ms | +2.75%              | +4.10%        |
| q21   | sf2   | sorted group   | 660.4 -> 612.1 ms | +6.63%              | +6.85%        |

- Sorted single-key group microbench (12M rows, TPC-H-like 1..7 row runs):
  MIN/MAX 16.8 -> 13.5 ms (`-19.6%`), COUNT+MIN/MAX 22.4 -> 14.9 ms
  (`-33.5%`), SUM 16.9 -> 16.2 ms; dense SUM+COUNT prefetch locality 1 ->
  locality 0 at distance 16 reduced loop time `74.8 -> 68.5 ms` (`-8.4%`).
- Profile node evidence on SF2: q21 sorted group10 `65.8 -> 56.6 ms`
  (`-14.0%`) and group8 `54.1 -> 51.5 ms` (`-4.8%`) in paired node samples;
  q17 group1 remained dominated by random 6.4 MB dense-cell lookups.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary; new
  fixtures cover filtered sorted MIN/MAX, filtered sorted SUM and dense
  count-only selection.

## Decision log

| Observation                                                                                                      | Decision                                                                                   |
| ---------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| Sorted equal-key runs update the same output row repeatedly, creating a dependent load/store chain per input row | Keep active aggregates in locals and flush once per key change                             |
| Dense direct SUM+COUNT cells are 16 bytes and the array exceeds L2; random updates thrash shared caches          | Prefetch future domain cells at distance 16 with non-temporal hint                         |
| Branchless per-row output stores removed key branches but tripled output stores                                  | Rejected; measured slower than local register flush (`13.5 -> 17.8 ms`, `14.9 -> 23.3 ms`) |
| Prefetch distance/locality sweep showed distance 16 with locality 0 best; L2/L3 locality hints were worse        | Keep distance 16 and locality 0 for dense SUM+COUNT and count-only prefetch                |
| Host join probe future-key/bitmap prefetch was prototyped and measured on q5/q3/q9/q4                            | Reverted; q9/q4 regressed and gains were mixed, leaving join probes unchanged              |

## Rejected during W29

- Branchless sorted group variants that write output rows every input row:
  FLOPs were lower but store traffic dominated; rejected on microbench.
- Host probe future-key filter/slot prefetch in `lane_host_join_apply` and
  `lane_host_join_apply_semi`: mixed results (`q9` regression, `q4` mixed) and
  extra hash work on all rows; reverted.
- Dense prefetch distances 24/32 and locality 1/2: slower than distance 16 with
  locality 0 in the microbench sweep.
- Packing dense SUM+COUNT cells below 16 bytes was not pursued because packed
  12-byte cells risk misaligned split cache-line accesses and extra traffic.

## Verification gates

- `make test` (including filtered sorted MIN/MAX/SUM and dense count-only
  fixtures), `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.
- Changed C executable lines coverage 133/133 (100%, source 48/48, test
  fixtures 85/85) measured with gcov over `test_rel_kernel`.

## Boundaries and next

- Sorted local state applies only to I32/DATE single numeric keys with SUM,
  MIN/MAX or COUNT+MIN/MAX aggregate shapes; other shapes keep the generic
  sorted/hash paths.
- Dense prefetch is a hint inside existing dense direct admission, with no new
  policy gate or profile schema field; no query-name branches.
- Next targets: scan delimiter/parse fusion remains dominant overall; host join
  probe prefetch needs a quieter host or adaptive gating; multi-key and flow
  group state remain separate paths.
