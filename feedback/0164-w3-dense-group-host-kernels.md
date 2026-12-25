---
id: "0164"
title: "Wave 3: dense-domain direct groups, host column-key group kernels and closure dispositions"
status: done
priority: P0
area: [fullchain, group, codegen, closure, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Map dense single integer/date group keys directly to group slots, route column-key group aggregates to host kernels to cut JIT preparation, switch string hashing to word-wise chunks, and encode terminal candidate dispositions in the framework plan."
compat: "Adds group domain admission policy, generated direct group slots, host column-key group path, profile fields group_domain/group_host, regimes group_dense_domain_routed/group_host_kernel_routed, rule_dispositions/closure plan blocks; exact oracle and same-input fair receipts unchanged."
---

# Wave 3: dense-domain direct groups, host group kernels and closure dispositions

## Summary

- Single integer/date group keys with a dense bounded domain
  (`rows >= 1024`, non-zero span `<= rows` and `<= 4M`) map
  `key - min` directly into group slots in the generated kernel, removing
  hash probing and key comparison for q13/q17/q15-like groups.
- Column-key groups with direct column/count aggregates (single string key
  or multi-key groups) run on host hash/sorted kernels and skip LLVM group
  emission. q16 compile drops from about 19.4 ms to 11.6 ms; q4/q22 also skip
  group functions.
- `aigen_rel_hash_bytes` now hashes 8/4/2/1-byte chunks with length mixing
  and xorshift folding instead of a per-byte multiply chain; q16 JIT group
  hashing improved about 5.8 ms before the host group switch.
- Profile adds `group_domain` and `group_host`; framework adds facts and
  regimes `group_dense_domain_routed` and `group_host_kernel_routed`, and
  suppresses `group_compact_state_layout` when domain/host groups cover the
  hash group rows.
- Framework plans now emit a `rule_dispositions` registry and `closure`
  block (`terminal`, `registry_complete`, `matched_rules`, `open_rules`);
  all catalog candidate rules have terminal dispositions, so the refreshed
  terminal plan reports `next_action=hold_or_extend_measurement` with no
  open rules.

## A/B evidence

Paired profile A/B previous main vs Wave 3 (same SF2 inputs; profile values):

| Slice                | Old profile                | Wave 3 profile                            | Decision                                 |
| -------------------- | -------------------------- | ----------------------------------------- | ---------------------------------------- |
| q13 group 3          | 33.78 ms, buckets 524288   | 21.45 ms, buckets 299999, group_domain=1  | dense direct slots                       |
| q17 group 1          | 158.14 ms, buckets 1048576 | 115.03 ms, buckets 400000, group_domain=1 | dense direct slots                       |
| q16 compile          | 19.40 ms                   | 11.59 ms                                  | host column-key group kernels skip JIT   |
| q16 group 7+8 (host) | 17.12 + 12.83 ms JIT       | 17.18 + 12.96 ms                          | compile saving outweighs small host cost |
| q15 group 3          | 2.92 ms                    | 2.28 ms                                   | dense direct slots                       |
| q4 compile           | 15.74 ms                   | 13.08 ms                                  | host string-key group kernel             |
| q22 compile          | 24.33 ms                   | 21.30 ms                                  | host column-key group kernels            |

Rejected experiments kept as evidence:

- Routing every column-key group to host (including single numeric keys)
  regressed q13 group from 23 to 46 ms, q17 group from 118 to 256 ms and
  q18 sorted group from 51 to 151 ms; the final policy uses host kernels
  only for single-string or multi-key groups and keeps single numeric keys
  on the generated direct/sorted kernels.
- Inline LLVM length-one string hash/key-equal blocks cut q1 group by only
  about 5% while q16 compile grew about 3.5 ms; reverted in favor of the
  word-wise host hash.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.140370-0.434145` of DuckDB time; all `<= 0.50`.
- Worst is q16 SF1 at `0.434145` (was `0.497811`); q16 SF2
  `0.413597`; q13 SF1/SF2 `0.223200` / `0.200375`; q17
  SF1/SF2 `0.369871` / `0.345591`.
- SF2 profile suite 22 cases, 0 failures; global regimes include
  `group_dense_domain_routed` and `group_host_kernel_routed`; terminal
  plan closure has `open_rules=[]`.
- Receipts and profile are bound to source digest `806ecf584f77134e4dc88cee2b42538286eafe338866070a8bc0929a49f2a608`.

## Verification gates

- Local `make test`, `make test-filc`, framework 17 tests; remote
  `test_rel_kernel`, `test_rel`, profile runner pass.
- `code-lint` changed files 0 findings; `md-lint`, `check-public-tree.py`,
  `git diff --check`; CI gates passed on the delivered PR.
- New kernel tests cover dense domain direct group with filter selection and
  host multi-key/string group hash across streamed tiles.

## Files

| Component                                                            | Role                                                             |
| -------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`               | Dense/domain group admission policy                              |
| `src/aigen_rel_codegen.c`                                            | Direct group-slot branch and host group kernel emission skip     |
| `src/aigen_rel_lane.c`                                               | Word-wise string hash, host group kernels, profile fields        |
| `include/aigen_rel_codegen.h`, `include/aigen_rel_exec.h`            | Shared IO domain fields and host group declaration               |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`               | Group profile fields and JSON serialization                      |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`            | Group regimes, rule exclusions, disposition registry and closure |
| `tests/test_rel.c`, `tests/test_rel_kernel.c`                        | Policy boundaries and dense/host group kernel fixtures           |
| `docs/terminal-state.md`, `docs/fullchain-optimization-framework.md` | Terminal closure matrix and framework policy/regime docs         |
