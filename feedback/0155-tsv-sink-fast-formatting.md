---
id: "0155"
title: "TSV sink fast-path formatting: per-field single reserve, two-digit table and direct row terminators"
status: done
priority: P2
area: [sink, tsv, formatting, micro]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Reduce Q16 TSV sink phase by combining separator and payload reserves, formatting integers/decimals with a two-digit table and writing newlines directly."
compat: "Output bytes stay identical; sink phase is measured in paired receipts and remains outside the source digest except for sink source bytes."
---

# TSV sink fast-path formatting

## Summary

Sink time was already small in full-chain receipts (Q16 SF2 was the largest
at ~2.25 ms for 24,623 rows), so this round bounds the change to formatting
and buffer reservation overhead:

- `sink_write_field` computes the field with separator prefix in one reserve
  and writes tab plus payload in one pass.
- `aigen_tsv_sink_i64` and decimal scaling format whole/fraction groups with
  a 200-byte two-digit lookup table and backward placement.
- `aigen_tsv_sink_date` and `aigen_tsv_sink_end_row` write into stack/local
  storage or the sink buffer directly instead of calling `reserve`.
- Output hash for Q16 SF2 stayed identical (`e4fd1901f57d...`).

### Results

| Scenario     | sink median          | speedup | output bytes | output hash |
| ------------ | -------------------: | ------: | -----------: | ----------- |
| Q16 SF2 sink | 2.236 ms -> 2.023 ms | 0.9047x | identical    | identical   |

The bound matches the earlier assessment: 21 of 22 SF2 queries already had
sink < 0.2 ms, so TSV sink optimization has small end-to-end upside.

### Verification gates

- `make test` passes (`test_raw` canonical sink output and extremes).
- Remote `test_raw` passes.
- Q16 paired A/B output SHA-256 prefix identical across baseline/candidate.
- `code-lint`, `make lint-docs`, `check-public-tree.py` pass.
