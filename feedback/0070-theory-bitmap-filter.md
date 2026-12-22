---
id: "0070"
title: "Theory-driven runtime filter: dense-domain bitmap beats blocked bloom by 12% when range fits"
status: done
priority: P0
area: [join, runtime-filter, theory, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Replace a probabilistic bloom with an exact dense-domain bitmap when the admitted key range fits the filter budget"
compat: "Plan gains bitmap_filter; requires runtime_filter and bloom_bits, rejects blocked_bloom and ranges larger than bloom_bits. Bloom remains the fallback."
---

# Dense-domain static bitmap filter

## Summary

The fidx/pidx lesson is to start from a closed-form cost model and the
information-theoretic bound instead of tuning a proxy.

For a join key that is an integer in a known range, a static bitmap is the
direct-address membership structure: one bit per possible key, exact
membership, no false positives, and one word load plus a mask per probe.

The plan admits it only when the build key domain range fits the
caller-allocated filter bits.

Closed-form comparison for Q3 SF1 (`bloom_bits = 8,388,608` bits = 1 MiB,
build groups N = 726,663, key range R = 6,000,000 bits = 0.716 MiB):

| Structure               | Memory bits   | False-positive probability / notes                                                    |
| ----------------------- | ------------: | ------------------------------------------------------------------------------------- |
| Bitmap (admitted)       | R = 6,000,000 | 0 false positives; 2 signed compares + sub + 1 word load + bit mask                   |
| Blocked 2-hash bloom    | B = 8,388,608 | approx `(1 - e^{-2N/B})^2` = 2.5% at load 0.173; adds false chain probes              |
| Byte bloom (2 separate) | B = 8,388,608 | same FP class, two byte loads instead of one aligned word                             |
| Information lower bound | `log2 C(U,N)` | ~3.26M bits (~408 KiB) at U=6M, N=726k; bitmap is 1.84x bound but O(1) direct address |

The bitmap is not a derived payload field and does not require rank/select
structures (Elias-Fano lost to pointer overhead in the fidx experience).

It is a direct membership summary over the admitted key domain, built in the
same build pass as the hash table and probed before touching the table.

Paired 21-round grid at SF1 capacity 1M (predeclared 1% margin, filter on):

| Candidate                                   | median ms | relMAD | Delta vs blocked | Decision        |
| ------------------------------------------- | --------: | -----: | ---------------: | --------------- |
| `baseline_compact_c32_filter_hoist`         | 51.624    | 0.009  | +8.19%           | dominated       |
| `baseline_compact_c32_filter_blocked_hoist` | 47.716    | 0.003  | baseline         | dominated       |
| `baseline_compact_c32_bitmap_filter_hoist`  | 41.996    | 0.017  | -12.00%          | carried by plan |

At SF2 with the same 8M-bit budget, the build key range is 12,000,000 bits >
8,388,608 bits, so validation rejects the bitmap candidate (`bitmap filter
key range exceeds bloom_bits`), leaving bloom as the fallback.

Forcing the bloom on at SF2 capacity 4M measured 117.935 ms against the
filter-off baseline near 95 ms; the adaptive policy keeps the filter off
there. This is a scenario boundary, not a universal win.

`aigen_join_bench` now promotes the rule: after the adaptive filter
decision, if the filter is on and the plan is not sorted merge, it validates
a `bitmap_filter` variant and adopts it only when the range fits

`bloom_bits`; otherwise the blocked-bloom path remains.
`AIGEN_GATE_BITMAP_FILTER=1` exercises the reference and generated kernel on
the synthetic gate.

## Architecture / Flow

```text
graph: flat
[adaptive runtime filter on] + [build key min/max range]
                          |
          [range <= bloom_bits ?]
             |                         |
            yes                       no
             |                         |
[dense bitmap: one bit/key]   [blocked bloom word]
             |                         |
[exact membership, 1 load]    [2.5% FP at SF1 budget]
             |
[paired grid SF1: 41.996 ms vs 47.716 ms blocked, 51.624 ms byte bloom]
             |
[bench auto-admits bitmap; SF2 range > budget falls back to bloom]
```

`include/aigen_join.h` adds `bitmap_filter` and layout range/admission
fields; `src/aigen_join.c` validates the mode, scans build key min/max and
mirrors the bitmap in the reference; `src/aigen_join_codegen.c` emits

`emit_bitmap_set` and `emit_bitmap_maybe` (range guard, word index and
mask); `src/aigen_join_grid.c` adds the bitmap candidate and receipt field;
`tests/test_join_kernel.c` and `Makefile` add the bitmap gate.

## Code targets

| Target                                        | Change                                                                    |
| --------------------------------------------- | ------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `bitmap_filter` flag plus layout key range and admission fields           |
| `src/aigen_join.c`                            | Bitmap validation, reference set/test, range bound                        |
| `src/aigen_join_codegen.c`                    | Dense bitmap set/maybe helpers and dispatch from filter call sites        |
| `src/aigen_join_bench.c`                      | Auto-admit bitmap when filter on and range fits; record `bitmap_filter`   |
| `src/aigen_join_grid.c`                       | `baseline_compact_c32_bitmap_filter_hoist` candidate and receipt metadata |
| `tests/test_join_kernel.c`, `Makefile`        | `AIGEN_GATE_BITMAP_FILTER` gate                                           |
| `scripts/compare_q3.py`                       | Propagate `bitmap_filter` into engine config                              |
| `docs/receipts/join-architecture-2026-12-18/` | Bitmap grids and auto-plan decisions at SF1/SF2                           |

## Verification gates

- Synthetic gate: `AIGEN_GATE_BITMAP_FILTER=1 ./build/test_join_kernel` exact;
  reference and kernel agree.
- Grid SF1: all three arms exact/eligible, relMAD <= 0.017, auto-plan carries
  bitmap and drops byte/blocked bloom as dominated.
- Grid SF2: bitmap rejected by validation with the explicit range reason;
  forced bloom-on is slower than filter-off, matching the adaptive policy.
- Full repository gates and final suite rerun before commit; final suite uses
  sorted merge at single-thread and two-level hash at four-thread, with bitmap
  exercised by the gate and fallback policy.

## Decision log

| Observation                                                             | Decision                                                                             |
| ----------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| Bitmap uses 0.716 MiB vs 1 MiB bloom and has zero false positives       | Admit dense-domain bitmap when key range fits bloom_bits                             |
| Bitmap wins SF1 filter-on by 12.00% vs blocked and 18.66% vs byte bloom | Promote bitmap in bench adaptive filter path; keep blocked bloom fallback            |
| SF2 range 12M bits exceeds 8M budget                                    | Reject bitmap at validation and retain bloom; record the boundary honestly           |
| Forced filter on at SF2 is slower than filter-off                       | Keep adaptive threshold policy; do not force a filter just to use bitmap             |
| Information lower bound ~3.26M bits but needs rank/select               | Reject Elias-Fano/rank structures for now; direct bitmap wins on implementation cost |
