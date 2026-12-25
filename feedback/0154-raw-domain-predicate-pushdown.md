---
id: "0154"
title: "Same-input raw-domain predicate pushdown: filter raw fields before typed decoding with conservative fallback"
status: done
priority: P0
area: [fullchain, raw, predicate, scan, policy, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Filter selective multi-column predicates directly over raw field bytes during the tile scan, decoding only kept rows while preserving exact typed validation and oracle semantics."
compat: "Adds raw scalar parse API, a flat numeric/date raw filter and row-filtered tile scanning, raw-predicate profile facts/regime/rule and tests; query semantics and timing protocol stay unchanged, unsupported predicates decline to the existing path."
---

# Same-input raw-domain predicate pushdown

## Summary

With lazy payload and tiled fusion, selective multi-column scans still decode
predicate columns for rows that will be rejected. The Vortex lesson is to
evaluate predicates on encoded values and decode only surviving rows.

This round adds a general, conservative raw-domain filter path:

- `aigen_raw_parse_scalar` exposes the exact strict parser for single fields.
- `aigen_rel_raw_compile` compiles plan predicates into raw nodes and, when
  the predicate is a flat conjunction of numeric/date column-vs-constant
  comparisons, builds a packed `aigen_raw_filter`.
- `aigen_raw_tile_set_filter` makes the filtered tile scan evaluate the
  filter during delimiter scanning, keeps valid rows compactly as slices and
  still checks every row's field count and line numbers.
- Unknown or malformed fields keep the row; the checked typed filter still
  runs on kept rows as the exact oracle/fallback.
- Admission requires a supported flat filter, at least two distinct predicate
  columns and a selective (`<= 50%`) sample; single-column date predicates
  decline because baseline lazy payload already defers their payload and a
  measured q14/q15 regression was observed without the gate.

Q6 SF2 keeps `11,995,948` raw rows with `227,633` candidates; only q6 is
admitted while q14/q15/q10 stay on baseline. Q6 ratio moves from
`0.189256`/`0.186362` to `0.173697`/`0.169719` (SF1/SF2).

### Design

| Component                                                 | Role                                                                                              |
| --------------------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| `include/aigen_raw.h`, `src/aigen_raw.c`                  | Scalar parse API, fast raw filter, row-filtered scan and input-row counter                        |
| `include/aigen_rel_raw.h`, `src/aigen_rel_raw.c`          | Plan predicate compilation, flat fast filter and reference raw selector used by tests             |
| `src/aigen_rel_lane.c`                                    | Scan/filter and chain raw admission, kept-row decode and profile telemetry                        |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`    | `scan_raw_admit` policy with predicate-column and selectivity gates                               |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`    | `raw_predicate`, `raw_rows`, `raw_candidates` profile facts                                       |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | Raw regime, candidate and candidate-clearing rule tests                                           |
| `tests/test_raw.c`, `tests/test_rel.c`                    | Filtered scan, kept-row decode, field-count error line, fast-filter compile and policy boundaries |

### Verification gates

- `make test`: local C suites pass including raw filter and vortex source tests.
- Remote `test_rel`, `test_rel_kernel`, `test_raw`, `test_parquet_write`,
  `test_vortex_source` pass.
- Remote `test-flow-tools` passes: flow tools 4, auto-plan 42, framework 12;
  `test-parquet-tools` passes 5.
- Full-chain receipts refreshed at the new source digest; all 44 exact and
  eligible in `0.140502-0.583367` of DuckDB time. Q6 ratios: SF1
  `0.189256` -> `0.173697`, SF2 `0.186362` -> `0.169719`.
- Changed-line coverage: 73.61% (1233/1675 executable changed lines).
- `code-lint`, `make lint-docs`, `check-public-tree.py`, `git diff --check` pass.
