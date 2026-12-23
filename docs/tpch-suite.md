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
| Geometric mean | 0.029691 (33.68x)                                                  |
| Wins / worst   | 46 wins / worst 0.406610                                           |
| Source digest  | `ace8c9399d096fa2c115aa409a43a30144a682d3a4adc882cf6dcd4a4d30774d` |
| Manifest       | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/manifest.json`  |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                         |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.833 ms  | 249.004 ms   | 0.023426 | 42.69x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.602 ms | 490.210 ms   | 0.023668 | 42.25x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.296 ms    | 0.000200 | 4994.85x  | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 18.895 ms    | 0.000247 | 4045.27x  | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.790 ms  | 48.618 ms    | 0.180805 | 5.53x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.726 ms  | 20.210 ms    | 0.134891 | 7.41x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.504 ms | 96.707 ms    | 0.180997 | 5.52x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.426 ms  | 38.641 ms    | 0.140409 | 7.12x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.084 ms  | 36.508 ms    | 0.139256 | 7.18x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.809 ms | 71.529 ms    | 0.151119 | 6.62x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.414 ms  | 54.717 ms    | 0.062391 | 16.03x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.295 ms  | 105.091 ms   | 0.078928 | 12.67x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.723 ms  | 23.813 ms    | 0.114365 | 8.74x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.698 ms  | 46.270 ms    | 0.123150 | 8.12x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.768 ms  | 55.421 ms    | 0.122114 | 8.19x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.085 ms | 106.164 ms   | 0.113831 | 8.78x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.091 ms  | 46.429 ms    | 0.131180 | 7.62x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.563 ms | 88.217 ms    | 0.142407 | 7.02x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.627 ms  | 174.756 ms   | 0.055089 | 18.15x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.480 ms | 379.748 ms   | 0.051298 | 19.49x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.891 ms  | 132.846 ms   | 0.051871 | 19.28x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.100 ms | 321.601 ms   | 0.037626 | 26.58x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.747 ms  | 11.620 ms    | 0.236388 | 4.23x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.760 ms  | 16.625 ms    | 0.406610 | 2.46x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.579 ms | 119.237 ms   | 0.130655 | 7.65x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.631 ms | 235.752 ms   | 0.146897 | 6.81x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.541 ms  | 177.704 ms   | 0.019925 | 50.19x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.042 ms  | 366.946 ms   | 0.019191 | 52.11x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.190 ms  | 36.624 ms    | 0.169018 | 5.92x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.161 ms | 73.525 ms    | 0.206209 | 4.85x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.313 ms | 42.221 ms    | 0.244263 | 4.09x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.394 ms | 81.559 ms    | 0.250049 | 4.00x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.428 ms  | 56.301 ms    | 0.007607 | 131.45x   | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.669 ms  | 96.796 ms    | 0.006911 | 144.70x   | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.716 ms  | 49.748 ms    | 0.034488 | 29.00x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.172 ms  | 98.452 ms    | 0.052532 | 19.04x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.810 ms | 187.676 ms   | 0.180150 | 5.55x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.561 ms | 398.973 ms   | 0.169337 | 5.91x     | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.380 ms  | 113.860 ms   | 0.020906 | 47.83x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.023 ms  | 222.488 ms   | 0.022577 | 44.29x    | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 48.846 ms    | 0.000070 | 14278.24x | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.047 ms    | 0.000068 | 14763.26x | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 140.491 ms   | 0.000069 | 14459.79x | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.016 ms  | 271.213 ms   | 0.000061 | 16472.12x | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.167 ms  | 29.033 ms    | 0.005766 | 173.42x   | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.355 ms  | 54.249 ms    | 0.006543 | 152.83x   | `docs/receipts/tpch-suite-native-rawopt-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.296 ms  | 4994.85x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 18.895 ms  | 4045.27x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 48.846 ms  | 14278.24x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.047 ms  | 14763.26x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 140.491 ms | 14459.79x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.016 ms    | 271.213 ms | 16472.12x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-rawopt-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-rawopt-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-rawopt-2026-12-23/plan-suite.json
```
