# fidx integration test (test only)

`tests/test_fidx.c` adapts ai-gen raw TSV column slices to the user's `fidx`
library so string index behavior is tested directly against `fidx`, not
through a bespoke signature format.

**This adapter is test-only.** It is not linked into `aigen_rel_bench` or the
full-chain engine, and it has no DuckDB comparison, timing receipt or
performance claim.

A separate fair string-kernel path remains the only lever counted in
full-chain results.

## Dependency

The test compiles the public `fidx` API and sources from a fidx checkout:

- default directory: `../fidx`
- pinned revision: `0097796dd49ffe1ac8513a255002b2b7716f68b8`
- override with `make FIDX_DIR=/path/to/fidx test-fidx`

The default CI gate stays standalone and does not fetch external repositories;
run `test-fidx` explicitly with a fidx checkout. The adapter uses only
`include/fidx.h` APIs:

- `fidx_col_writer_open`, `fidx_col_writer_begin`, `fidx_col_writer_add`,
  `fidx_col_writer_end`, `fidx_publish`, `fidx_col_writer_close`
- `fidx_verify_file`, `fidx_open`, `fidx_column`, `fidx_lookup_blocks`,
  `fidx_and_blocks`, `fidx_emit_ranges`

## Fixture and checks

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

The test report is a correctness fixture, not a benchmark:

- [`receipts/fidx-index-test-2026-12-25/test-report.json`](receipts/fidx-index-test-2026-12-25/test-report.json)

## Commands

```bash
make FIDX_DIR=/path/to/fidx build/test_fidx
./build/test_fidx --report /tmp/fidx-report.json
```

The report records `protocol: test-only-no-comparison`, candidate counts and
`false_negatives: 0`; it has no DuckDB timings or speedup ratios.
