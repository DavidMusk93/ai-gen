---
id: "0161"
title: "Wave 1b: host-only join kernels for semi/anti build joins to cut q16 JIT compile budget"
status: done
priority: P0
area: [fullchain, join, compile, jit, routing, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Skip JIT join build/probe kernel generation when the host dense/hash join path owns a single integer/date key join whose build side is a semi/anti join, reducing q16 compile time and total latency."
compat: "Adds shared aigen_rel_join_host_only predicate, codegen/lane skip of JIT join kernels for that shape, and host hash fallback in lane_join_direct for empty/sparse/probe-heavy cases. Same semantics, exact oracle, fair protocol unchanged."
---

# Wave 1b: host-only join compile budget

## Summary

Wave 1 skipped no JIT kernels; q16 still paid 22.9 ms compile for six JIT
functions, including join6 build/probe that the host direct join path already
owned. This wave routes compile work to the host when the shape is known:

- `aigen_rel_join_host_only` returns true for single-column integer/date key
  joins whose build side is itself a semi/anti join (the q16 inner join over
  filtered partsupp anti-join shape).
- `aigen_rel_codegen` and lane lookup skip emitting/looking up JIT join
  build/probe kernels for those nodes.
- `lane_join_direct` now takes `allow_hash_fallback`: it keeps the dense-domain
  direct arrays when admitted, otherwise builds a host hash table with exact
  key comparison, handling empty/sparse/probe-heavy tables without JIT.
- A broader "all anti joins" rule made chain swap tests crash because streamed
  semi/anti join swap paths still require JIT swap kernels; the rule was
  narrowed back to build-side semi/anti joins.

## A/B evidence

Paired A/B before the whole host/routing change vs after (exact oracle,
identical output hash):

| Query   | Old ms  | New ms  | New / old |
| ------- | ------: | ------: | --------: |
| q3 SF2  | 746.91  | 743.15  | 0.9950    |
| q5 SF2  | 798.11  | 794.67  | 0.9957    |
| q7 SF2  | 1005.02 | 998.39  | 0.9934    |
| q9 SF2  | 1234.17 | 1233.03 | 0.9991    |
| q12 SF2 | 702.09  | 700.67  | 0.9980    |
| q16 SF1 | 80.66   | 72.15   | 0.8945    |
| q16 SF2 | 136.28  | 122.71  | 0.9004    |
| q21 SF2 | 1022.65 | 1006.51 | 0.9842    |
| q22 SF2 | 93.96   | 93.39   | 0.9940    |

q16 compile dropped from 22.86 to about 19.4 ms in profile runs.

## Fresh receipts and terminal status

- 44 fair receipts refreshed: all exact, eligible and quiet-verified in
  `0.140517-0.514113` of DuckDB time.
- q16 SF1 improves from `0.536392` to `0.514113`; q16 SF2 from `0.460235` to
  `0.450481`.
- SF2 profile suite 22 cases, 0 failures; `join_dense_domain_probed` remains in
  `.plan.json` global regimes.
- Terminal criterion `worst <= 0.50` is still open by about 2 ms on q16 SF1;
  next waves: W2 predicate ordering/host numeric filters, W3 scan/string
  modeling, W4 remaining topn/group layout.

## Verification gates

- Local `make test`, `make test-filc`, framework 14 tests; remote
  `test_rel_kernel`, `test_rel`, profile runner pass.
- `code-lint` changed files 0 findings; `md-lint` 187 files pass;
  `check-public-tree.py` clean; `git diff --check` pass.
- Fair receipts and profile bound to the new repo digest.

## Files

| Component                                                | Role                                                            |
| -------------------------------------------------------- | --------------------------------------------------------------- |
| `include/aigen_rel_exec.h`                               | Shared host-only join predicate declaration                     |
| `src/aigen_rel_lane.c`                                   | Host-only predicate, direct/hash fallback join, skip JIT lookup |
| `src/aigen_rel_codegen.c`                                | Skip JIT join build/probe codegen for host-only joins           |
| `docs/fullchain-optimization-framework.md`               | Host join only policy row                                       |
| `docs/native-fullchain.md`, `README.md`, `feedback/0157` | Refreshed fair tables and ranges                                |
