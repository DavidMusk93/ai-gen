---
id: "0069"
title: "ClickHouse-style 256-bucket two-level hash: wins four-thread Q3, rejected single-thread"
status: done
priority: P0
area: [join, parallel, layout, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Split concurrent build ownership into 256 hash buckets with bucket-local chains, following ClickHouse two-level hash join"
compat: "slot_partition_shift now denotes the bucket shift; bucket ownership is (bucket & (workers-1)). Existing slot-range candidates with ranges == workers behave identically."
---

# 256-bucket two-level hash build

## Summary

ClickHouse 25.1 splits the join hash table into 256 buckets and fills
buckets concurrently, then probes through the shared table; 25.2 removes
build mutex contention.

This iteration translates that shape into the existing generated join ABI
without changing the probe/window contract:

- hash slot is still the full multiply-shift slot in `[0, capacity)`;
- the top 8 bits of the slot pick one of 256 buckets, each bucket owning
  `capacity / 256` contiguous slots;
- linear probing wraps inside the bucket (`base | ((slot + 1) & (bucket_size-1))`)
  and is bounded by the bucket size;
- in a four-worker phase-split candidate, a worker inserts only buckets where
  `(bucket & (workers - 1)) == partition_index`, so builders never share a
  bucket and no lock is needed; probe row windows stay disjoint;
- because the flat table reserves static bucket slices, no separate merge pass
  is needed (unlike ClickHouse's dynamically sized bucket tables).

`emit_probe_chain` already confines chains to `1 << slot_partition_shift`
slots. The only codegen change is the build ownership mask:
`(first_slot >> slot_partition_shift) & (partition_count - 1) == partition_index`.

For the old slot-range candidates where bucket count equals workers, the
mask is identity. Grid prepare sets the shift from `capacity / 256` for the
two-level candidates.

Paired 21-round grids at the predeclared 1% margin, all arms exact and eligible:

| Scenario     | slot-range ms | two-level 256 ms | Delta  | Auto-plan decision         |
| ------------ | ------------: | ---------------: | -----: | -------------------------- |
| SF1 t1 cap1M | 65.638        | 67.815           | +3.32% | keep plain hash; reject t1 |
| SF1 t4 cap2M | 23.863        | 22.265           | -6.70% | carry two-level 256        |
| SF2 t4 cap4M | 49.255        | 46.183           | -6.24% | carry two-level 256        |

Single-thread two-level is slower because linear-probing wrap inside a
4,096-slot bucket adds boundary collisions and bucket selection overhead
without the concurrent-build benefit.

Four-thread builds gain because each owner writes a dense interleaved set of
small bucket ranges instead of one large contiguous range; per-bucket
working sets also stay small for probe chains.

The promoted four-thread suite runner uses
`shared4_twolevel256_c32_defer_hoist`; single-thread Q3 uses the admitted
sorted merge from feedback 0068, with plain hash as the fallback when

ordering is not proven.

## Architecture / Flow

```text
graph: flat
[capacity slots] -> [256 hash buckets of capacity/256 slots]
                          |
        [build worker p owns buckets where bucket & (P-1) == p]
                          |
        [chain wraps only inside its bucket; bound = bucket_size]
                          |
        [phase barrier; probe workers own disjoint row windows]
                          |
        [shared probe through the same bucket-local chains]
                          |
   [paired grid: t1 two-level rejected +3.3%; t4 two-level wins -6.7% / -6.2%]
                          |
   [promote four-thread suite runner; keep plain/slot-range candidates]
```

## Code targets

| Target                                        | Change                                                                                                |
| --------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | Clarify `slot_partition_shift` bucket-shift semantics                                                 |
| `src/aigen_join_codegen.c`                    | Bucket-owner mask on build guard; chain confinement already uses the bucket shift                     |
| `src/aigen_join_grid.c`                       | `baseline_twolevel256_c32_hoist` and `shared4_twolevel256_c32_defer_hoist`; `two_level` receipt field |
| `feedback/0069-two-level-bucket-build.md`     | This decision note                                                                                    |
| `docs/receipts/join-architecture-2026-12-18/` | Three paired grids and three auto-plan decisions for t1/t4 SF1/SF2                                    |
| `scripts/compare_q3.py`                       | Propagate `two_level` from grid receipts when present (final suite rerun uses the new candidate)      |

## Verification gates

- All three grid receipts report both arms exact and eligible with relMAD
  <= 0.017 (21 alternating rounds, 1% margin).
- `auto_plan.py` carries `q3/baseline_compact_c32_hoist/O3` at t1 (rejecting
  two-level there) and `q3/shared4_twolevel256_c32_defer_hoist/O3` at t4 both
  scales, dropping the old slot-range arm.
- Existing slot-range gates in `tests/test_join_kernel.c` (`run_slots`) cover
  the generalized ownership formula for 1/2/4 owners; new gate runs are part of
  `make test-lane`.
- Final eight-scenario suite rerun after all join directions replaces the t4
  candidate name in receipts and checks DuckDB top-10 answers.

## Decision log

| Observation                                                            | Decision                                                                                |
| ---------------------------------------------------------------------- | --------------------------------------------------------------------------------------- |
| ClickHouse 25.1 uses 256 buckets for concurrent build and shared probe | Implement bucket shift/ownership in generated kernel with existing ABI                  |
| t1 two-level is 3.32% slower than plain compact hash                   | Reject two-level for single-thread; single-thread Q3 uses sorted merge when admitted    |
| t4 two-level is 6.70% / 6.24% faster at SF1/SF2                        | Carry `shared4_twolevel256_c32_defer_hoist` for four-thread suite runner                |
| Static bucket slices avoid a separate merge pass                       | Keep flat table reservation; note per-bucket load risk near full capacity as a residual |
| Fixed-runtime-filter candidate is measured; adaptive filter off at t4  | Record the exact flags in the receipt; keep the adaptive grid policy for future sweeps  |
