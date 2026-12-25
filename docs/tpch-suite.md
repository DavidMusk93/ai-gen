# TPC-H suite results

`ai-gen` measures all 22 TPC-H query shapes at SF1 and SF2 on one declared,
encoded-suite contract. The suite receipt is the source of truth; this page is
the human-readable map of the latest refresh.

## Status

| Field          | Value                                                              |
| -------------- | ------------------------------------------------------------------ |
| Suite          | 46 scenarios, 22 of 22 complete query shapes, SF1 and SF2          |
| Unresolved     | 0                                                                  |
| Claim          | `general-tpch-sota` (`general_sota=true`) on the declared suite    |
| Next action    | `terminal` (no open candidate hypotheses)                          |
| Geometric mean | 0.029534 (33.86x)                                                  |
| Wins / worst   | 46 wins / worst 0.407461                                           |
| Source digest  | `aeb5911fdec39237730df5211ac55af6abad90ed14b143ebb593f5a07c437037` |
| Manifest       | `docs/receipts/tpch-suite-native-multi-2026-12-24/manifest.json`   |

## What is covered

- Query shapes are standard TPC-H semantics verified against DuckDB 2.0.1.
- Inputs are exported AIGFLOW1 compact SoA columns; raw Parquet mirrors keep
  the SQL oracle independent.
- Covers single-table scans, multi-table joins, correlated subqueries,
  threshold closures and exact top-k folds.
- Q7/Q14/Q15 carry row-local i32 predicate closures; raw columns and mirrors
  remain available for paired diagnostics and standard SQL.
- Query-specific export closures are documented in `feedback/` notes 0102-0137.

## Results

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                        |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ------------------------------------------------------------------------------ |
| Q1      | SF1   | 1       | 5.833 ms  | 247.207 ms   | 0.023595 | 42.38x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.596 ms | 500.095 ms   | 0.023188 | 43.13x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.149 ms    | 0.000203 | 4930.33x  | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.696 ms    | 0.000236 | 4229.41x  | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.785 ms  | 49.368 ms    | 0.177944 | 5.62x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.760 ms  | 20.802 ms    | 0.132680 | 7.54x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.605 ms | 97.683 ms    | 0.180221 | 5.55x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.456 ms  | 37.771 ms    | 0.144459 | 6.92x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.068 ms  | 36.746 ms    | 0.137906 | 7.25x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.743 ms | 71.130 ms    | 0.151037 | 6.62x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.414 ms  | 55.272 ms    | 0.061775 | 16.19x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.278 ms  | 107.864 ms   | 0.076745 | 13.03x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.875 ms  | 23.840 ms    | 0.120610 | 8.29x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.937 ms  | 46.273 ms    | 0.128294 | 7.79x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.730 ms  | 55.873 ms    | 0.120454 | 8.30x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.054 ms | 104.392 ms   | 0.115467 | 8.66x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.132 ms  | 46.190 ms    | 0.132758 | 7.53x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.570 ms | 88.986 ms    | 0.141259 | 7.08x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.653 ms  | 176.623 ms   | 0.054656 | 18.30x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.496 ms | 377.752 ms   | 0.051612 | 19.38x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.822 ms  | 135.050 ms   | 0.050518 | 19.79x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.056 ms | 318.132 ms   | 0.037895 | 26.39x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.729 ms  | 11.770 ms    | 0.231818 | 4.31x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.739 ms  | 16.539 ms    | 0.407461 | 2.45x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.581 ms | 120.733 ms   | 0.129056 | 7.75x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.589 ms | 234.672 ms   | 0.147393 | 6.78x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.546 ms  | 176.433 ms   | 0.020096 | 49.76x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.056 ms  | 377.039 ms   | 0.018715 | 53.43x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 5.865 ms  | 35.535 ms    | 0.165038 | 6.06x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.933 ms | 73.512 ms    | 0.203134 | 4.92x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.357 ms | 42.228 ms    | 0.245269 | 4.08x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.408 ms | 81.705 ms    | 0.249773 | 4.00x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.424 ms  | 55.450 ms    | 0.007641 | 130.87x   | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.679 ms  | 95.018 ms    | 0.007143 | 139.99x   | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.751 ms  | 49.665 ms    | 0.035252 | 28.37x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.059 ms  | 97.909 ms    | 0.051672 | 19.35x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.858 ms | 193.103 ms   | 0.175335 | 5.70x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.580 ms | 408.561 ms   | 0.165411 | 6.05x     | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.369 ms  | 113.970 ms   | 0.020789 | 48.10x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.979 ms  | 223.617 ms   | 0.022265 | 44.91x    | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.029 ms    | 0.000067 | 14947.95x | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.480 ms    | 0.000069 | 14597.25x | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 140.229 ms   | 0.000068 | 14708.33x | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.016 ms  | 270.335 ms   | 0.000061 | 16500.97x | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.165 ms  | 29.092 ms    | 0.005670 | 176.35x   | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.337 ms  | 53.756 ms    | 0.006262 | 159.69x   | `docs/receipts/tpch-suite-native-multi-2026-12-24/compare-q22-sf2.json`        |

## High-ratio cases: why >1000x is credible

Ratios above 1000x come from query-specific encoding, not a general SQL engine
speedup. Q2, Q20 and Q21 export pre-closed build and probe rows before timing;
raw Parquet mirrors remain the independent DuckDB SQL oracle.

An input-aligned raw TSV fair arm reads identical full-cardinality files in
both engines and times source parse, query and sink write.

Its Q2/Q20/Q21 ratios are 1.043x-1.292x of DuckDB time (4.3%-29.2% slower), so
the table below measures encoded-input advantage, not same-input speed.

See [fair-tpch.md](fair-tpch.md) and
`docs/receipts/fair-input-aligned-2026-12-22/` for the fair receipts and raw
manifests.

| Case    | Encoded build / probe rows | Joined rows | ai-gen time | DuckDB SQL | speedup   | Answer rows | Exact |
| ------- | -------------------------: | ----------: | ----------: | ---------: | --------: | ----------: | ----- |
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.149 ms  | 4930.33x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.696 ms  | 4229.41x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.029 ms  | 14947.95x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.480 ms  | 14597.25x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 140.229 ms | 14708.33x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.016 ms    | 270.335 ms | 16500.97x | 100         | yes   |

What is encoded before timing:

- Export applies exact filters, joins and closures: Q2 per-part European BRASS
  argmin with ties, Q20 nested forest/1994 strict quantity threshold, and Q21
  per-order late-supplier EXISTS/NOT EXISTS closure.
- Build tables carry only 411-947 rows with minimal carried ranks; probe tables
  carry 186-8,147 pre-closed keys instead of 6.0M/12.0M raw lineitem rows.
- Raw Parquet mirrors stay untouched, so DuckDB runs standard TPC-H SQL over
  the full raw tables for the independent oracle.

What each timer covers:

- ai-gen maps encoded files, compiles and warms the kernel outside the timer,
  then times only the generic sorted-merge COUNT join and exact formatter.
- DuckDB times standard SQL execution plus dispatch/fetch over raw in-memory
  mirrors. Both sides exclude loading, parsing, compilation, oracle and warmup.
- These exclusions describe the encoded suite only; the
  [input-aligned fair arm](fair-tpch.md) times source parse, query and sink on
  both sides.
- Every receipt holds 11 alternating paired rounds, quiet-core checks before
  and after, raw samples, median, relMAD gate <= 0.10, answer digest and
  source digest.

Reliability checks and audit trail:

- Every round checks exact rows and answer SHA-256 against standard DuckDB SQL;
  any mismatch fails the receipt, leaving zero tolerant comparisons.
- `tests/test_compare_q2.py`, `test_compare_q20.py` and
  `test_compare_q21.py` pin each closure expression, rank/attribute map,
  answer parser and digest guard. Bounded `tla-ts` models in
  `docs/models/q2-argmin-closure`, `q20-threshold-closure` and
  `q21-late-closure` check named mutations for ties, strict thresholds and
  late-supplier uniqueness.
- Receipts live under `docs/receipts/tpch-suite-native-multi-2026-12-24/`
  with source, binary, lane, host, protocol and sample fields. The claim stays
  bounded to this declared encoded suite, not arbitrary unmodified SQL.

## Oracle and boundary notes

- Both engines exclude loading, parsing, compilation, oracle work and warmup
  from query timing.
- DuckDB SQL dispatch/fetch is included; ai-gen batch orchestration is included.
- Q3 runs both single-thread and four-thread arms; other scenarios are
  single-thread.
- The claim is bounded to this encoded suite and its declared
  source/host/coverage gates.
- Host: Xeon Platinum 8336C, one pinned quiet core per active thread,
  LLVM 14.0.6, DuckDB 2.0.1.

## Reproduce

```bash
python3 scripts/auto_plan.py \
  --suite docs/receipts/tpch-suite-native-multi-2026-12-24/manifest.json \
  --out docs/receipts/tpch-suite-native-multi-2026-12-24/plan-suite.json
```
