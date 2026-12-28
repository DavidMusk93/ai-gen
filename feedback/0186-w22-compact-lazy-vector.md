---
id: "0186"
title: "W22: vectorized compact-lazy row decode and wider compact admission"
status: done
priority: P0
area: [physical-performance, raw-scan, lazy-decode, cache-locality]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Reduce raw scan/deferred-decode time by vectorizing compact-lazy field boundary discovery and allowing compact offsets across the full lazy-admitted selectivity range."
compat: "Raw parser exact semantics, oracle checks, public API and profile schema unchanged; SF1 local paired evidence only, official SF2 44-receipt refresh still pending because local raw SF2 fixture is absent."
---

# W22: vectorized compact-lazy decode

## Summary

- Compact-lazy scans store one row offset and rescan selected row delimiters
  when decoding deferred columns; vectorized delimiter scanning cuts that
  work, and compact offsets now cover all lazy-admitted selectivity (`<=1/2`)
  instead of only `<=1/8`.
- First real positive direction since W21: 10-query SF1 paired evidence
  (21/11 alternating rounds, exact oracle every run) gives weighted execute
  benefit `+2.095%` (1980.0 -> 1938.5 ms), 7/10 queries positive.
- Representative component wins: q7 lineitem scan `+15.8%`, q19 filter
  `+17.3%`, q10 scan `+20.2%` / filter `+29.4%`, q15 filter `+21.0%`, q22
  filter `+29.3%`, q14 filter `+17.4%`.
- Shared-host paired totals remain noisy (q4/q12 negative totals despite
  positive filter nodes); evidence is scoped to `sf1-compact-lazy-2026-12-28/paired-ab.json`.
  Do not treat this as a full SF2 receipt closure.

## Changes

| File                                                       | Change                                                                                                                                                           |
| ---------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `src/aigen_raw.c`                                          | Compact-lazy multi decode scans field delimiters with SSE2 `delimiter_mask16` chunks, stops at the last requested field, and keeps scalar fallback near file end |
| `src/aigen_rel_policy.c`                                   | Compact-lazy admission uses full lazy selectivity range; vector decode makes offset rescan pay                                                                   |
| `tests/test_raw.c`                                         | Adds long-row multi-chunk compact-lazy vector decode test                                                                                                        |
| `tests/test_rel.c`                                         | Updates compact admission policy expectations                                                                                                                    |
| `docs/receipts/sf1-compact-lazy-2026-12-28/paired-ab.json` | Paired SF1 evidence with per-query and node benefits                                                                                                             |

## Evidence

| Query | Rounds | Execute benefit | Key component                |
| ----- | -----: | --------------: | ---------------------------- |
| q4    | 21     | -2.29%          | filter2 +28.2%               |
| q5    | 11     | +1.18%          | scan0 +10.7%                 |
| q7    | 21     | +4.58%          | scan5 +15.8%                 |
| q8    | 11     | +0.80%          | scan0 +10.3%                 |
| q10   | 11     | +10.67%         | scan2 +20.2%, filter4 +29.4% |
| q12   | 21     | -0.43%          | filter3 +12.8%               |
| q14   | 11     | -1.00%          | filter1 +17.4%               |
| q15   | 11     | +1.61%          | filter2 +21.0%               |
| q19   | 21     | +5.42%          | filter2 +17.3%               |
| q22   | 11     | +3.29%          | filter5 +29.3%               |

## Verification gates

- `make test` and `make test-filc` pass; `tests/test_raw.c` covers long-row
  multi-chunk compact decode; `tests/test_rel.c` covers new admission range.
- Exact `aigen_rel_bench` oracle passed every paired run (`oracle_verified`
  true) across the 19-query generated SF1 fixture.
- `make lint-docs`, `python3 scripts/check-public-tree.py`, `git diff --check`
  and PR CI gates pass.

## Boundaries and next

- Measurements use a shared 128-core host on core 31; same-binary controls
  show ±1-3% paired noise, so use node/component deltas for attribution and
  refresh official SF2 44 receipts + 22-query profile when SF2 raw data is
  restored.
- Next physical targets: continue scan dominance (delimiter/decode fusion),
  q7 join chain layout, and the advisor's next fidx/pidx cross-repo rounds per
  `docs/models/optimization-advisor/fidx-pidx.md`.
- Optimization remains open-ended; this wave proves compact-lazy vector decode
  pays, not a terminal state.
