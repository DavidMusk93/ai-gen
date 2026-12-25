# fidx integration test and fixture comparison (test only)

`tests/test_fidx.c` adapts ai-gen raw TSV column slices to the user's `fidx`
library and compares it on the same fixture with the legacy row-signature
prototype, which is kept only under `tests/` as a baseline.

**This adapter and comparison are test-only.** They are not linked into
`aigen_rel_bench` or the full-chain engine. There is no DuckDB comparison,
timing receipt or performance claim in full-chain results.

## Dependency

The test compiles the public `fidx` API and sources from a fidx checkout:

- default directory: `../fidx`
- pinned revision: `0097796dd49ffe1ac8513a255002b2b7716f68b8`
- override with `make FIDX_DIR=/path/to/fidx test-fidx`

The target is explicit and optional; it is not part of `make test` or
full-chain timing. The adapter uses only `include/fidx.h` APIs:

- `fidx_col_writer_open`, `fidx_col_writer_begin`, `fidx_col_writer_add`,
  `fidx_col_writer_end`, `fidx_publish`, `fidx_col_writer_close`
- `fidx_verify_file`, `fidx_open`, `fidx_column`, `fidx_lookup_blocks`,
  `fidx_and_blocks`, `fidx_emit_ranges`

## Fixture and correctness checks

The test writes a 4,096-row raw TSV and opens it through `aigen_raw_open`,
then builds one `.fidx` sidecar from two projected string columns:

| Column    | fidx pipeline     | Predicate tested  | Exact rows |
| --------- | ----------------- | ----------------- | ---------: |
| `comment` | `h(r)`            | `FIDX_EQ`         | 16         |
| `phone`   | `h(sub(r, 0, 2))` | `FIDX_PREFIX`     | 1,024      |
| both      | EQ + PREFIX AND   | `fidx_and_blocks` | 16         |

`comment` places `target-comment` in one contiguous 16-row window; `phone`
clusters two-character prefixes in 1,024-row windows. The test verifies:

- candidate block ranges cover every exact matching row (zero false negatives);
- exact evaluation on candidates equals a full linear scan;
- absent EQ and absent PREFIX keys reduce to zero exact rows;
- an unsupported PREFIX probe on the full-key `h(r)` pipeline reports
  `FIDX_UNAVAILABLE`, which the caller treats as no narrowing;
- source-id mismatch, column mismatch, group-row mismatch and byte-flipped
  corruption are rejected by fidx.

## fidx vs legacy signature fixture comparison

The legacy `AISX0001` 128-bit row-signature prototype is compiled only into
this test as `tests/legacy_signature_index.c`. Both indexes use the same
4,096-row fixture and exact verification:

| Metric (4,096-row fixture)    | fidx (2 columns) | legacy signature (2 columns) |
| ----------------------------- | ---------------: | ---------------------------: |
| Index bytes                   | 13,135           | 131,200                      |
| EQ candidate / exact rows     | 65 / 16          | 16 / 16                      |
| PREFIX candidate / exact rows | 1,105 / 1,024    | 1,044 / 1,024                |
| EQ lookup ns per probe        | 71.9             | 2,455.2                      |
| Substring LIKE support        | no               | yes                          |

fidx is 10x smaller and about 34x faster per EQ probe on this fixture,
while the row-signature baseline gives narrower EQ candidates and is the only
one of the two supporting arbitrary substring LIKE segments.

The capability difference matters: fidx predicates are EQ and fixed-slice
PREFIX only.

The test report is a correctness and fixture-only comparison:

- [`receipts/fidx-index-test-2026-12-25/test-report.json`](receipts/fidx-index-test-2026-12-25/test-report.json)

It records `protocol: test-only-no-duckdb-comparison` and
`index_comparison.duckdb_compared: false`; it has no DuckDB timings, speedup
ratios or full-chain index contribution.

## Commands

```bash
make FIDX_DIR=/path/to/fidx build/test_fidx
./build/test_fidx --report /tmp/fidx-report.json
```
