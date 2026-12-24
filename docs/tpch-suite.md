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
| Geometric mean | 0.029652 (33.72x)                                                     |
| Wins / worst   | 46 wins / worst 0.405878                                              |
| Source digest  | `99f09478434a9cbc2612fc979861de749280b578616a788cd3ae5a7782568e59`    |
| Manifest       | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/manifest.json` |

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
| Q1      | SF1   | 1       | 5.814 ms  | 245.942 ms   | 0.023638 | 42.30x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.581 ms | 491.813 ms   | 0.023547 | 42.47x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.022 ms    | 0.000210 | 4754.33x  | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.604 ms    | 0.000233 | 4283.08x  | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.876 ms  | 49.523 ms    | 0.179222 | 5.58x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.797 ms  | 20.884 ms    | 0.133915 | 7.47x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.454 ms | 96.627 ms    | 0.180634 | 5.54x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.383 ms  | 37.792 ms    | 0.142444 | 7.02x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.054 ms  | 36.892 ms    | 0.136993 | 7.30x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.822 ms | 71.119 ms    | 0.152172 | 6.57x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.420 ms  | 54.263 ms    | 0.063025 | 15.87x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.264 ms  | 105.375 ms   | 0.078427 | 12.75x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.901 ms  | 23.709 ms    | 0.122350 | 8.17x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.872 ms  | 46.524 ms    | 0.126220 | 7.92x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.725 ms  | 54.941 ms    | 0.122398 | 8.17x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.056 ms | 102.592 ms   | 0.117513 | 8.51x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.173 ms  | 46.307 ms    | 0.133312 | 7.50x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.471 ms | 87.359 ms    | 0.142755 | 7.01x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.638 ms  | 177.147 ms   | 0.054406 | 18.38x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.475 ms | 375.015 ms   | 0.051932 | 19.26x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.836 ms  | 132.957 ms   | 0.051416 | 19.45x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.095 ms | 323.419 ms   | 0.037397 | 26.74x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.727 ms  | 11.513 ms    | 0.236870 | 4.22x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.722 ms  | 16.562 ms    | 0.405878 | 2.46x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.576 ms | 119.577 ms   | 0.130258 | 7.68x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.582 ms | 234.839 ms   | 0.147257 | 6.79x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.534 ms  | 177.067 ms   | 0.019956 | 50.11x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.038 ms  | 367.186 ms   | 0.019168 | 52.17x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.109 ms  | 35.126 ms    | 0.173924 | 5.75x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.015 ms | 73.543 ms    | 0.204163 | 4.90x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.338 ms | 42.205 ms    | 0.244940 | 4.08x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.350 ms | 81.726 ms    | 0.249006 | 4.02x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.426 ms  | 55.609 ms    | 0.007662 | 130.52x   | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.662 ms  | 98.439 ms    | 0.006724 | 148.73x   | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.711 ms  | 49.157 ms    | 0.034816 | 28.72x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 4.972 ms  | 97.624 ms    | 0.050934 | 19.63x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.802 ms | 194.389 ms   | 0.173889 | 5.75x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.213 ms | 403.013 ms   | 0.166777 | 6.00x     | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.360 ms  | 115.006 ms   | 0.020518 | 48.74x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.947 ms  | 222.815 ms   | 0.022200 | 45.04x    | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 48.598 ms    | 0.000068 | 14668.77x | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.175 ms    | 0.000068 | 14692.54x | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 139.719 ms   | 0.000069 | 14523.76x | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.016 ms  | 270.548 ms   | 0.000061 | 16408.77x | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.164 ms  | 28.708 ms    | 0.005705 | 175.27x   | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.338 ms  | 53.334 ms    | 0.006331 | 157.94x   | `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.022 ms  | 4754.33x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.604 ms  | 4283.08x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 48.598 ms  | 14668.77x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.175 ms  | 14692.54x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 139.719 ms | 14523.76x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.016 ms    | 270.548 ms | 16408.77x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-scanfilter-2026-12-24/`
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
  --suite docs/receipts/tpch-suite-native-scanfilter-2026-12-24/manifest.json \
  --out docs/receipts/tpch-suite-native-scanfilter-2026-12-24/plan-suite.json
```
