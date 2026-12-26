# String search acceleration: data, model and dynamic routing

This round applies the lakehouse search-optimization lesson to native
full-chain string paths: measure string data first, model literal patterns
as small search programs, then route each filter to the cheapest exact kernel.

Unsupported cases fall back to the existing per-row path and every candidate
is verified exactly against raw text.

The same-input raw TSV full-chain protocol remains the fairness baseline.
Index experiments are test-only and use the user's `fidx` library through
[`tests/test_fidx.c`](../tests/test_fidx.c).

They are not wired into the full-chain engine or any comparison. See
[fidx-test.md](fidx-test.md) for the test-only index contract.

## Data observations

Measurements on SF2 raw exports:

| Data fact                                                       | Value                                    |
| --------------------------------------------------------------- | ---------------------------------------- |
| `orders.o_comment` rows / raw bytes (q13 SF2)                   | 3,000,000 rows / 192,618,361 bytes       |
| `o_comment` unique values in a 500k sample                      | 497,633 (~99.5% unique)                  |
| `o_comment` typical length                                      | 55-69 bytes                              |
| `o_comment LIKE '%special%requests%'` sample match rate         | 5,379 / 500,000 (1.08%)                  |
| `special` / `requests` single literal frequency in a 1M sample  | 9.27% / 15.09% of rows                   |
| `lineitem` shipmode + shipinstruct unique values in 500k sample | 11 (7 modes, 4 instructions)             |
| `lineitem` returnflag + linestatus unique values in 500k sample | 5                                        |
| `orders` orderpriority unique values in 500k sample             | 5                                        |
| `part` brand + type unique values in 400k sample                | 175                                      |
| `customer` phone values in 300k sample                          | 300,000 unique, 7 two-character prefixes |

Low-cardinality columns are already hot in word-width equality kernels, so a
per-scan dictionary encode pass would cost more than it amortizes for a
single filter.

High-cardinality free text is the expensive case: q13's `NOT LIKE` filter
spent about 110 ms per 3M rows before this round.

## Model

### Pattern program and literal kernels

`aigen_rel_like_compile_pattern` classifies a LIKE pattern into exact,
anchored prefix/suffix and a small list of literal segments. Codegen routes:

- exact and anchored single-segment LIKE to inline word-sized compares;
- constant string equality, `STARTS` and `ENDS` to 8/4/2/1-byte unaligned
  loads instead of one load/compare per byte;
- short group-key strings to host word-wise hash and length-class key
  equality helpers;
- general LIKE programs to the host literal matcher.

The host matcher uses two-byte SSE2 candidate masks and word-sized literal
checks. For simple host-routed LIKE filters, a data-sampled anchor chooses the
rarest literal segment.

### Contiguous buffer anchor scan

When slices are dense, strictly ordered and the sampled anchor matches at most
25% of rows, the host column kernel scans the mapped raw byte range once for
the anchor literal and maps hits back to rows by slice offsets.

It then runs exact pattern verification only on candidate rows. AVX2 is
selected at runtime when available; SSE2 and scalar tails remain the fallback.
Underscore patterns and low-selectivity anchors keep the exact per-row path.

This is the same-input fair route. It removes per-row function/branch overhead
on long free-text columns while still reading the captured raw TSV.

### Index testing (not in comparisons)

The earlier custom row-signature prototype was removed because it was weak
and its DuckDB comparison was not fair. The only index test now builds a
`fidx` sidecar directly with the user's `fidx` library from ai-gen raw TSV
slices.

It checks EQ, PREFIX and multi-column AND candidate masks plus exact
verification. It records no DuckDB comparison or performance claim. Details
are in [fidx-test.md](fidx-test.md).

## Dynamic routing table

| Observed shape                                       | Route                                                  | Fallback                         |
| ---------------------------------------------------- | ------------------------------------------------------ | -------------------------------- |
| Constant string EQ/NE/STARTS/ENDS (length 1-17)      | Inline word-width compare by constant chunks           | JIT generic compare              |
| LIKE exact or one anchored literal                   | Inline length + word affix compare                     | Per-row program                  |
| Simple LIKE filter, unanchored literal, sample <=25% | Contiguous mapped-buffer anchor scan + exact check     | Per-row host scan                |
| Underscore / unsupported pattern                     | Exact backtracking program                             | JIT fallback                     |
| Group string keys                                    | Host word-wise hash and length-class key-equal helpers | Host C helpers; no JIT switch IR |

The routing decision depends on data distributions (anchor sample rate, ordinal
slices) and pattern shape (anchors, segment lengths, wildcards), never on a
query name. `fidx` is not part of this routing or any full-chain comparison.

## Results

| Slice / query                   | Previous            | This round          | Notes                               |
| ------------------------------- | ------------------: | ------------------: | ----------------------------------- |
| q13 SF1 fair full chain         | 134.6 ms, 0.302323x | 102.3 ms, 0.226909x | exact, eligible                     |
| q13 SF2 fair full chain         | 258.7 ms, 0.283162x | 192.3 ms, 0.208987x | relMAD 0.0062 / 0.0084              |
| q13 SF2 filter node             | 110.4 ms (mode 1)   | 47.0 ms (mode 4)    | 57% lower filter node               |
| q19 SF2 profile total           | 499.5 ms            | 495.0 ms            | filter 147.7 -> 142.6 ms            |
| q16 SF2 profile total           | 114.8 ms            | 100.2 ms            | part filter 7.7 -> 5.2 ms           |
| q1 SF2 profile total            | 866.7 ms            | 845.6 ms            | short string group keys unchanged   |
| All 44 fair full-chain receipts | 0.140391-0.497811x  | 0.131-0.382x        | all exact, eligible, quiet-verified |

The same-input q13 total improves by 24-29% because scan parse (~88 ms) and
group/join (~42 ms) dominate after the filter drops.

All paired receipts remain exact and quiet-host eligible. No index result is
included in these tables or receipts.

## Files and commands

| Component                                                 | Role                                                           |
| --------------------------------------------------------- | -------------------------------------------------------------- |
| `src/aigen_rel.c`, `src/aigen_rel_codegen.c`              | Word kernels, LIKE shape routing and contiguous buffer scan    |
| `src/aigen_rel_lane.c`                                    | Host column LIKE route and profile mode 4                      |
| `tests/test_fidx.c`                                       | Test-only fidx sidecar build/lookup/exact verification adapter |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | String kernel regime/candidate rule                            |
| `docs/fidx-test.md`                                       | fidx integration test contract and pinned fidx revision        |

```bash
make build/test_rel test
make FIDX_DIR=/path/to/fidx test-fidx
```
