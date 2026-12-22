# Compact count admission

This finite design model isolates integer width. It assumes a zeroed count and
at most one contribution per input row, and puts all rows into one group. It
does not model hash resolution, scheduling or floating-point accumulation.

`CountBound.cfg` explores rows 0..4 with a maximum stored count of 3.
Admission rejects four rows. `CountBound-mutation.cfg` removes admission and
violates `CountExact`: four contributions wrap to zero.

The mutation graph is partial; the correct runs finish exploration. This is
an abstraction of a 32-bit bound, not an observed production overflow or an
unbounded proof.

| Model action | Implementation mapping                                                                   |
| ------------ | ---------------------------------------------------------------------------------------- |
| Init         | Grid calloc and fused clear; a whole run begins with zero counts                         |
| Validate     | `aigen_join_validate`: reject `probe.rows > UINT32_MAX` for compact counts               |
| Probe        | `increment_count`: scalar and batched kernels use a plan-selected i32/i64 load/add/store |
| Finish       | Build/probe barriers precede the count and gather phases                                 |

The real-code replay sets dataset metadata to `UINT32_MAX+1` without
allocating billions of rows.

Before the guard, `test_join_kernel` fails with
`compact counts admitted UINT32_MAX+1 probe rows`; after the guard it
rejects that input and accepts `UINT32_MAX`.

This replays admission, not four billion kernel increments. Normal
generated-kernel regressions check exact counts, two/four owners, epochs,
scalar/batch eight and guarded packed allocations.

The public receipts `join-counts-model-good-rerun-2026-12-17.json`,
`join-counts-model-mutation-2026-12-17.json`, and
`join-counts-model-alignment-2026-12-17.json` retain staged input hashes,

source hashes, tool versions and exit/completion state. Paths are normalized
for public release. The accompanying logs and complete state ledgers derive
from TLC.

```text
graph: flat
[zeroed count] -> [row admission] -> [probe increments] -> [exact count]
                        |
                        v
                [oversized rejected]
```

The diagram is a mechanism projection. It omits `rows`, `visited`, `stored` and
`phase` valuations; `alignment-states.txt` retains the full checked ledger.
