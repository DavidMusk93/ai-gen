---
id: "0159"
title: "Fix q16 JIT compile regression by routing group string keys back to host helpers; add fixture-only fidx vs legacy signature head-to-head"
status: done
priority: P0
area: [fullchain, string, routing, regression, fidx, testing]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Eliminate the q16 compile-time regression from unconditionally emitted inline string-key IR, confirm 0.619932x is aigen/DuckDB ratio not a DuckDB loss, and answer the missing fidx-vs-legacy index comparison with a test-only fixture head-to-head."
compat: "Removes inline short-string hash/equality LLVM IR from group codegen in favor of existing host helpers; keeps constant string word compares and LIKE routing; restores the legacy signature index only under tests/ as a test-only baseline; no DuckDB index comparison or full-chain index contribution."
---

# String routing fix and fidx vs legacy fixture comparison

## Summary

User questions:

- Was `fidx` compared with the previous homegrown index?
- Does `0.619932x` mean a performance regression, and where is the dynamic
  routing?

Findings:

1. `0.619932x` is `aigen / DuckDB` (q16 SF1), so `< 1` means ai-gen is faster
   than DuckDB (about 1.61x), not a loss to DuckDB. However, paired A/B
   against pre-string commit `ae88e3c` showed q16 SF1 was 5.4% slower in
   wall time and SF2 2.6% slower: a real regression from the string round.
2. Root cause was not the string filter, which improved, but JIT preparation:
   `src/aigen_rel_codegen.c` emitted 6/7-block switch+phi inline IR for every
   group string key hash and equality. q16 has multiple string group keys, so
   compile time rose 23.1 ms -> 30.8 ms while execute time stayed flat/improved.
3. Routing group string keys back to the existing length-optimized host
   helpers (`aigen_rel_hash_bytes`, `aigen_rel_key_equal`) restores compile
   time to 22.8 ms. Paired A/B after the fix: q16 SF1 82.01 -> 80.29 ms
   (0.9790x), SF2 139.04 -> 136.00 ms (0.9782x), outputs identical and exact.
4. There had been no direct fidx-vs-legacy index comparison; 0158 deleted the
   old index as requested. 0159 restores the legacy signature code only under
   `tests/legacy_signature_index.c` and runs a fixture-only head-to-head with
   fidx. No DuckDB comparison or full-chain index contribution is added.

## Fixture-only index comparison

Both indexes run on the same 4,096-row raw TSV fixture with exact verification:

| Metric (4,096 rows, 2 columns) | fidx          | legacy signature |
| ------------------------------ | ------------: | ---------------: |
| Index bytes                    | 13,135        | 131,200          |
| EQ candidate / exact rows      | 65 / 16       | 16 / 16          |
| PREFIX candidate / exact rows  | 1,105 / 1,024 | 1,044 / 1,024    |
| EQ lookup ns per probe         | 71.9          | 2,455.2          |
| Substring LIKE support         | no            | yes              |

fidx is 10x smaller and about 34x faster per EQ probe on this fixture; the
legacy row-level signature gives narrower EQ candidates and supports substring
LIKE segments that fidx's EQ/PREFIX-only API cannot express.

Both keep zero false negatives with exact candidate verification.

The test report is `docs/receipts/fidx-index-test-2026-12-25/test-report.json`
with `protocol: test-only-no-duckdb-comparison`,
`index_comparison.duckdb_compared: false` and no performance comparison
against DuckDB.

## Dynamic routing status

- Fair same-input routing remains data/pattern based: constant string
  EQ/NE/STARTS/ENDS and anchored LIKE use inline word compares; simple LIKE
  filters use a host column kernel; unanchored selective literals sample the
  rarest anchor and scan contiguous mapped bytes with AVX2/SSE2 when the
  sampled anchor matches at most 25% of rows; unsupported cases fall back
  exactly.
- Group string keys now route to the host helpers compiled with length-class
  optimizations rather than bloating every JIT module; this is the dynamic
  choice that removes the q16 compile regression.
- `fidx` remains test-only per user instruction; it is not in runtime routing
  or any full-chain comparison. `fidx` supports EQ/sliced PREFIX only, whereas
  q13 uses arbitrary substring LIKE.

## Verification gates

- Local `make test`, `make FIDX_DIR=../fidx-github test-fidx`, framework
  tests, `md-lint`, `check-public-tree.py`, `git diff --check` pass.
- Remote `test_rel_kernel`, `test_rel`, `test_raw`, `test-fidx`, flow and
  parquet tool suites pass.
- 44 fair full-chain receipts refreshed at the new source digest; all exact,
  eligible, quiet-verified in `0.140595-0.562564` of DuckDB time. q16 ratios
  move from 0.619932/0.501779 to 0.562564/0.492916
  (SF1/SF2); paired A/B vs pre-string baseline: 0.9790x SF1, 0.9782x SF2.
- `docs/receipts/fidx-index-test-2026-12-25/test-report.json` records
  zero false negatives, fixture head-to-head numbers and
  `duckdb_compared: false`; `tests/test_fidx.c` executable-line coverage is
  84.97% (311/366).
- Fil-C gate remains blocked by the environment's missing Fil-C libc header
  path.

## Files

| Component                                                | Role                                                     |
| -------------------------------------------------------- | -------------------------------------------------------- |
| `src/aigen_rel_codegen.c`                                | Removed inline group string switch IR; host helpers used |
| `tests/test_fidx.c`, `tests/legacy_signature_index.c/.h` | fidx test plus fixture-only legacy index comparison      |
| `Makefile`                                               | `test-fidx` compiles legacy baseline only into test      |
| `docs/fidx-test.md`, `docs/string-search.md`             | Comparison table and corrected routing documentation     |
| `feedback/0158-fidx-test-only.md`                        | Prior index removal context                              |
