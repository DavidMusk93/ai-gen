---
id: "0094"
title: "Host-native target rejected for the full-Q3 buildmaskfast_vec arm"
status: done
priority: P1
area: [join, multi-table, semi-join, target, measurement]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Test whether compiling the winning full-Q3 buildmaskfast_vec kernel for the host CPU beats the generic target used by that arm"
compat: "Diagnostic candidate only. The two temporary native grid candidate entries were reverted; kernel source, grid candidate list, bench admission, suite receipts and source digest are unchanged from 0093."
---

# Host-native target rejected for the full-Q3 buildmaskfast_vec arm

## Summary

Round 0093 selected `buildmaskfast_vec_c32_hoist` and its parallel4 variant
for full Q3.

That arm has `native_target=0`; this round tested adding the host native
target (`native_target=1`, same build-mask-vector and compact layout,
without match/skip/wide-skip/fuse/blockpass flags) as two temporary grid

candidates.

Clean 21-round semi-aware grids with 1% margin, run sequentially on the same
host:

| Scenario       | generic buildmaskfast_vec | native buildmaskfast_vec | change        |
| -------------- | ------------------------: | -----------------------: | ------------: |
| Q3 full SF1 t1 | 10.592 ms                 | 11.172 ms                | +5.48% slower |
| Q3 full SF2 t1 | 22.168 ms                 | 23.153 ms                | +4.44% slower |
| Q3 full SF1 t4 | 2.684 ms                  | 2.905 ms                 | +8.23% slower |
| Q3 full SF2 t4 | 5.707 ms                  | 6.065 ms                 | +6.27% slower |

The native target loses 4.4-8.2% across all four formats, well outside the
1% margin.

The likely causes are the native target's AVX-512 lowering/code generation
for the straight-line build mask and surrounding merge loops on this Cascade
Lake host (wider vectors and frequency/register-pressure

tradeoffs), whereas the generic target keeps the scalar straight-line
schedule that won in
0093. The native target does not help this shape.

## Decision

Reject; keep the generic `buildmaskfast_vec` and
`parallel4_buildmaskfast_vec` arms selected in 0093.

The temporary grid candidate entries were reverted, so the source digest and
the 0093 complete-Q3 suite receipts remain valid with no rerun needed. No
source change this round.

## Remaining Unknowns

- Semi rebuild is still serial (~0.11/0.21 ms t1); parallel/fused rebuild is
  the next structural option for four-thread.
- The merge position chain remains the single-thread limiter from 0087.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- Fusing semi membership construction into the kernel could remove the
  separate timed phase.
