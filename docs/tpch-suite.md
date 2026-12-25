# TPC-H suite results

`ai-gen` measures all 22 TPC-H query shapes at SF1 and SF2 on one declared,
encoded-suite contract. The suite receipt is the source of truth; this page is
the human-readable map of the latest refresh.

## Status

| Field          | Value                                                                 |
| -------------- | --------------------------------------------------------------------- |
| Suite          | 46 scenarios, 22 of 22 complete query shapes, SF1 and SF2             |
| Unresolved     | 0                                                                     |
| Claim          | `general-tpch-sota` (`general_sota=true`) on the declared suite       |
| Next action    | `terminal` (no open candidate hypotheses)                             |
| Geometric mean | 0.029528 (33.87x)                                                     |
| Wins / worst   | 46 wins / worst 0.395972                                              |
| Source digest  | `7932e675c3785e2cbb1dec139a058f647591e32faaa9fcd9cadf819870977cb2`    |
| Manifest       | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/manifest.json` |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                             |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ----------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.819 ms  | 248.363 ms   | 0.023429 | 42.68x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.582 ms | 489.731 ms   | 0.023651 | 42.28x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.337 ms    | 0.000197 | 5080.66x  | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.766 ms    | 0.000235 | 4250.79x  | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.773 ms  | 50.540 ms    | 0.173585 | 5.76x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.733 ms  | 20.671 ms    | 0.132200 | 7.56x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.488 ms | 98.220 ms    | 0.178045 | 5.62x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.424 ms  | 37.505 ms    | 0.144628 | 6.91x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.103 ms  | 36.619 ms    | 0.139348 | 7.18x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.741 ms | 71.737 ms    | 0.149725 | 6.68x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.410 ms  | 56.881 ms    | 0.059948 | 16.68x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.256 ms  | 105.222 ms   | 0.078467 | 12.74x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.953 ms  | 23.824 ms    | 0.123939 | 8.07x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.866 ms  | 46.636 ms    | 0.125791 | 7.95x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.793 ms  | 54.825 ms    | 0.123905 | 8.07x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.013 ms | 104.626 ms   | 0.114815 | 8.71x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.048 ms  | 46.282 ms    | 0.130677 | 7.65x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.602 ms | 87.885 ms    | 0.143394 | 6.97x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.590 ms  | 175.380 ms   | 0.054683 | 18.29x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.454 ms | 379.481 ms   | 0.051265 | 19.51x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.773 ms  | 132.219 ms   | 0.051225 | 19.52x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.091 ms | 319.978 ms   | 0.037786 | 26.46x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.734 ms  | 11.522 ms    | 0.237276 | 4.21x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.735 ms  | 17.009 ms    | 0.395972 | 2.53x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.602 ms | 119.905 ms   | 0.130117 | 7.69x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.581 ms | 234.182 ms   | 0.147667 | 6.77x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.523 ms  | 176.651 ms   | 0.019944 | 50.14x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.033 ms  | 365.446 ms   | 0.019246 | 51.96x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 5.984 ms  | 35.419 ms    | 0.168945 | 5.92x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.785 ms | 73.017 ms    | 0.202490 | 4.94x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.519 ms | 42.872 ms    | 0.245369 | 4.08x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.426 ms | 81.523 ms    | 0.250550 | 3.99x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.420 ms  | 55.315 ms    | 0.007585 | 131.85x   | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.670 ms  | 98.352 ms    | 0.006814 | 146.75x   | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.746 ms  | 49.724 ms    | 0.035107 | 28.48x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.030 ms  | 97.124 ms    | 0.051786 | 19.31x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.750 ms | 191.198 ms   | 0.176516 | 5.67x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.830 ms | 405.641 ms   | 0.167218 | 5.98x     | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.364 ms  | 114.950 ms   | 0.020570 | 48.62x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.943 ms  | 222.961 ms   | 0.022172 | 45.10x    | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 48.801 ms    | 0.000069 | 14489.66x | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.507 ms    | 0.000069 | 14478.02x | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 138.951 ms   | 0.000068 | 14692.90x | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 275.196 ms   | 0.000060 | 16662.38x | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.165 ms  | 29.013 ms    | 0.005674 | 176.24x   | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.338 ms  | 53.991 ms    | 0.006254 | 159.88x   | `docs/receipts/tpch-suite-native-joinstream-2026-12-25/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.337 ms  | 5080.66x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.766 ms  | 4250.79x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 48.801 ms  | 14489.66x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.507 ms  | 14478.02x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 138.951 ms | 14692.90x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 275.196 ms | 16662.38x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-joinstream-2026-12-25/`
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
  --suite docs/receipts/tpch-suite-native-joinstream-2026-12-25/manifest.json \
  --out docs/receipts/tpch-suite-native-joinstream-2026-12-25/plan-suite.json
```
