---
id: "0162"
title: "Wave 1c: cached mixed-key top-N sort and byte-swapped word string compare"
status: done
priority: P0
area: [fullchain, topn, sort, string, layout, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Cut q16 full-sort top-N latency and speed general string comparisons without changing semantics, closing the remaining gap to the terminal worst-ratio line."
compat: "Adds byte-swapped 8/4/2-byte string compare in compare_cells and cached integer/8-byte string-prefix sort keys for full top-N sorts with up to four int/string keys; unsupported key types and prefix ties fall back to exact compare_rows."
---

# Wave 1c: cached top-N sort keys and fast string compare

## Summary

- `compare_cells` string ordering now compares 8/4/2-byte chunks with
  byte-swapped unsigned comparison and scalar tail, falling back to exact
  length tie-break; this removes libc `memcmp` calls for most unequal chunks.
- Full top-N sort builds `topn_cached_row` entries (`row` + up to four 64-bit
  keys): integers stored as signed bit patterns, strings stored as their
  zero-padded big-endian 8-byte prefix. The comparator resolves on cached keys
  and uses exact `compare_cells` only on equal string prefixes; keys with
  F64 or more than four keys keep the existing `merge_sort_indices` path.
- Merge sort remains stable and exact oracle verification passes.

## A/B evidence

Paired A/B pre-string-sort vs after (exact oracle, identical output hash):

| Query   | Old ms  | New ms | New / old |
| ------- | ------: | -----: | --------: |
| q2 SF2  | 92.76   | 90.78  | 0.9787    |
| q10 SF2 | 528.85  | 519.24 | 0.9818    |
| q16 SF1 | 72.30   | 71.04  | 0.9825    |
| q16 SF2 | 125.76  | 121.95 | 0.9697    |
| q21 SF2 | 1007.46 | 992.92 | 0.9856    |

q16 top-N node dropped from 7.5 to 6.78 ms in profile; total profile run was
70.69 ms (compile 19.4 ms, execute 49.9 ms, sink 1.4 ms), placing q16 SF1 at
the terminal threshold pending the fresh receipt median.

## Fresh receipts

Fresh 44 receipts are all exact, eligible and quiet-verified:

- Overall ratio range: `0.139540-0.492319` of DuckDB time.
- Worst receipt q16 SF1: `0.492319` (was `0.514113`),
  which is below the terminal line `0.50`.
- q16 SF2: `0.435167` (was `0.450481`).
- SF2 profile suite: 22 cases, 0 failures; `join_dense_domain_probed` remains
  in global regimes.
- Terminal criterion `all 44 receipts <= 0.50` is now met; all four waves'
  receipts and profile are bound to the new repo digest.

## Verification gates

- Local `make test`, `make test-filc`, framework 14 tests; remote
  `test_rel_kernel`, `test_rel`, profile runner pass.
- `code-lint` changed sources 0 findings; `md-lint`, `check-public-tree.py`,
  `git diff --check` pass.
- Fair receipts/profile bound to the new repo digest.

## Files

| Component                                     | Role                                                |
| --------------------------------------------- | --------------------------------------------------- |
| `src/aigen_rel.c`                             | Byte-swapped string compare, cached top-N sort keys |
| `docs/fullchain-optimization-framework.md`    | Top-N sort cache policy note                        |
| `feedback/0162-cached-topn-string-compare.md` | This decision note                                  |
