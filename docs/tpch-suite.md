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
| Next action    | `optimize_or_measure` (all query shapes covered)                   |
| Geometric mean | 0.034421 (29.05x)                                                  |
| Wins / worst   | 46 wins / worst 0.405289                                           |
| Source digest  | `eae6b446b9c68e2ef26fb24dec3f5dcaf953aea4d8881251ba9ceb62c962e8a7` |
| Manifest       | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/manifest.json`   |

## What is covered

- Query shapes are standard TPC-H semantics verified against DuckDB 2.0.1.
- Inputs are exported AIGFLOW1 compact SoA columns; raw Parquet mirrors keep the SQL oracle independent.
- Covers single-table scans, multi-table joins, correlated subqueries, threshold closures and exact top-k folds.
- Query-specific export closures are documented in `feedback/` notes 0102-0135.

## Results

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup  | receipt                                                                        |
| ------- | ----- | ------: | --------: | -----------: | -------: | -------: | ------------------------------------------------------------------------------ |
| Q1      | SF1   | 1       | 5.829 ms  | 246.339 ms   | 0.023663 | 42.26x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.593 ms | 493.315 ms   | 0.023501 | 42.55x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q1-sf2.json`         |
| Q3 full | SF1   | 1       | 8.811 ms  | 51.657 ms    | 0.170570 | 5.86x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q3-full-sf1.json`    |
| Q3 full | SF2   | 1       | 17.601 ms | 99.069 ms    | 0.177660 | 5.63x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q3-full-sf2.json`    |
| Q3 full | SF1   | 4       | 2.837 ms  | 21.444 ms    | 0.132307 | 7.56x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 4       | 5.495 ms  | 39.004 ms    | 0.140894 | 7.10x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.136 ms  | 36.685 ms    | 0.140013 | 7.14x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 11.023 ms | 71.832 ms    | 0.153453 | 6.52x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.460 ms  | 55.576 ms    | 0.062266 | 16.06x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.310 ms  | 106.988 ms   | 0.077673 | 12.87x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 3.031 ms  | 23.973 ms    | 0.126428 | 7.91x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.918 ms  | 46.837 ms    | 0.126352 | 7.91x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.482 ms  | 57.049 ms    | 0.113623 | 8.80x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 14.325 ms | 109.580 ms   | 0.130722 | 7.65x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.246 ms  | 46.454 ms    | 0.134467 | 7.44x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.584 ms | 87.873 ms    | 0.143204 | 6.98x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.718 ms  | 178.526 ms   | 0.054434 | 18.37x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.614 ms | 383.751 ms   | 0.051110 | 19.57x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.882 ms  | 132.871 ms   | 0.051791 | 19.31x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.202 ms | 329.238 ms   | 0.037063 | 26.98x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.767 ms  | 11.741 ms    | 0.235666 | 4.24x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.800 ms  | 16.779 ms    | 0.405289 | 2.47x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.598 ms | 121.663 ms   | 0.128208 | 7.80x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.638 ms | 237.241 ms   | 0.146005 | 6.85x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.539 ms  | 179.466 ms   | 0.019721 | 50.71x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.052 ms  | 401.250 ms   | 0.017576 | 56.90x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q13-sf2.json`        |
| Q17     | SF1   | 1       | 1.841 ms  | 49.926 ms    | 0.036867 | 27.12x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.231 ms  | 98.010 ms    | 0.053369 | 18.74x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q17-sf2.json`        |
| Q14     | SF1   | 1       | 7.622 ms  | 35.571 ms    | 0.214286 | 4.67x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.463 ms | 74.580 ms    | 0.207334 | 4.82x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.251 ms | 42.672 ms    | 0.240226 | 4.16x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 19.727 ms | 83.292 ms    | 0.236837 | 4.22x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.424 ms  | 57.067 ms    | 0.007433 | 134.54x  | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.691 ms  | 97.900 ms    | 0.007053 | 141.78x  | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q16-sf2.json`        |
| Q21     | SF1   | 1       | 0.019 ms  | 140.653 ms   | 0.000134 | 7463.67x | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.034 ms  | 276.788 ms   | 0.000124 | 8038.45x | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q21-sf2.json`        |
| Q20     | SF1   | 1       | 0.011 ms  | 49.697 ms    | 0.000218 | 4583.74x | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.021 ms  | 100.798 ms   | 0.000204 | 4912.91x | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q20-sf2.json`        |
| Q2      | SF1   | 1       | 0.011 ms  | 13.086 ms    | 0.000863 | 1159.35x | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.022 ms  | 19.324 ms    | 0.001141 | 876.69x  | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q2-sf2.json`         |
| Q18     | SF1   | 1       | 33.771 ms | 196.095 ms   | 0.172217 | 5.81x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.505 ms | 427.070 ms   | 0.158066 | 6.33x    | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.608 ms  | 114.172 ms   | 0.022841 | 43.78x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.325 ms  | 223.715 ms   | 0.023803 | 42.01x   | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q19-sf2.json`        |
| Q22     | SF1   | 1       | 0.166 ms  | 29.052 ms    | 0.005715 | 174.99x  | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.356 ms  | 57.149 ms    | 0.006232 | 160.47x  | `docs/receipts/tpch-suite-writer-reuse-2026-12-22/compare-q22-sf2.json`        |

## Oracle and boundary notes

- Both engines exclude loading, parsing, compilation, oracle work and warmup from query timing.
- DuckDB SQL dispatch/fetch is included; ai-gen batch orchestration is included.
- Q3 runs both single-thread and four-thread arms; other scenarios are single-thread.
- The claim is bounded to this encoded suite and its declared source/host/coverage gates.
- Host: Xeon Platinum 8336C, one pinned quiet core per active thread, LLVM 14.0.6, DuckDB 2.0.1.

## Reproduce

```bash
python3 scripts/auto_plan.py   --suite docs/receipts/tpch-suite-writer-reuse-2026-12-22/manifest.json   --out docs/receipts/tpch-suite-writer-reuse-2026-12-22/plan-suite.json
```
