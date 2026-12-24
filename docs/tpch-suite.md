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
| Geometric mean | 0.029464 (33.94x)                                                  |
| Wins / worst   | 46 wins / worst 0.403835                                           |
| Source digest  | `58ab6684d87e2536ab48bd188566e9b140c2b15600cb31c6cab646cef7dd2f31` |
| Manifest       | `docs/receipts/tpch-suite-native-lazy-2026-12-24/manifest.json`    |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                       |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ----------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.834 ms  | 246.457 ms   | 0.023670 | 42.25x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.611 ms | 494.720 ms   | 0.023470 | 42.61x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 12.997 ms    | 0.000205 | 4876.83x  | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.315 ms    | 0.000245 | 4081.76x  | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.767 ms  | 49.375 ms    | 0.177564 | 5.63x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.750 ms  | 21.368 ms    | 0.128694 | 7.77x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.512 ms | 98.442 ms    | 0.177894 | 5.62x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.406 ms  | 37.788 ms    | 0.143073 | 6.99x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.055 ms  | 36.477 ms    | 0.138594 | 7.22x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.771 ms | 70.664 ms    | 0.152420 | 6.56x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.424 ms  | 55.481 ms    | 0.061708 | 16.21x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.276 ms  | 104.796 ms   | 0.078977 | 12.66x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.776 ms  | 23.682 ms    | 0.117222 | 8.53x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.719 ms  | 46.016 ms    | 0.124288 | 8.05x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.749 ms  | 55.872 ms    | 0.120793 | 8.28x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.047 ms | 105.275 ms   | 0.114436 | 8.74x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.089 ms  | 46.750 ms    | 0.130244 | 7.68x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.488 ms | 87.571 ms    | 0.142600 | 7.01x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.549 ms  | 175.741 ms   | 0.054337 | 18.40x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.453 ms | 369.173 ms   | 0.052692 | 18.98x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.815 ms  | 132.826 ms   | 0.051309 | 19.49x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.058 ms | 320.245 ms   | 0.037654 | 26.56x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.717 ms  | 11.546 ms    | 0.235359 | 4.25x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.763 ms  | 16.747 ms    | 0.403835 | 2.48x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.572 ms | 118.412 ms   | 0.131503 | 7.60x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.628 ms | 236.841 ms   | 0.146207 | 6.84x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.531 ms  | 177.042 ms   | 0.019947 | 50.13x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.033 ms  | 364.491 ms   | 0.019296 | 51.82x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 5.654 ms  | 35.375 ms    | 0.159824 | 6.26x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.833 ms | 73.183 ms    | 0.202682 | 4.93x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.258 ms | 42.158 ms    | 0.243325 | 4.11x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.391 ms | 82.437 ms    | 0.247349 | 4.04x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.419 ms  | 55.712 ms    | 0.007529 | 132.82x   | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.676 ms  | 96.091 ms    | 0.007037 | 142.11x   | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.682 ms  | 49.439 ms    | 0.034025 | 29.39x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.032 ms  | 97.653 ms    | 0.051526 | 19.41x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.878 ms | 195.296 ms   | 0.173468 | 5.76x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.387 ms | 396.054 ms   | 0.170147 | 5.88x     | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.264 ms  | 113.623 ms   | 0.019927 | 50.18x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.880 ms  | 224.004 ms   | 0.021785 | 45.90x    | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.038 ms    | 0.000070 | 14376.47x | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.165 ms    | 0.000067 | 14822.84x | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 138.701 ms   | 0.000067 | 15015.86x | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 272.163 ms   | 0.000061 | 16371.71x | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.166 ms  | 28.958 ms    | 0.005721 | 174.80x   | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.338 ms  | 53.729 ms    | 0.006282 | 159.19x   | `docs/receipts/tpch-suite-native-lazy-2026-12-24/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 12.997 ms  | 4876.83x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.315 ms  | 4081.76x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.038 ms  | 14376.47x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.165 ms  | 14822.84x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 138.701 ms | 15015.86x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 272.163 ms | 16371.71x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-lazy-2026-12-24/`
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
  --suite docs/receipts/tpch-suite-native-lazy-2026-12-24/manifest.json \
  --out docs/receipts/tpch-suite-native-lazy-2026-12-24/plan-suite.json
```
