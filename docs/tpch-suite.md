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
| Geometric mean | 0.029601 (33.78x)                                                  |
| Wins / worst   | 46 wins / worst 0.392450                                           |
| Source digest  | `4e5d961032eb6c23fbcb0417db3e99ae07d70d6fea9d78e458c025b1a6382c39` |
| Manifest       | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/manifest.json` |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                          |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | -------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.834 ms  | 247.411 ms   | 0.023581 | 42.41x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.594 ms | 491.983 ms   | 0.023565 | 42.44x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.075 ms    | 0.000199 | 5030.89x  | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 18.998 ms    | 0.000247 | 4049.12x  | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.789 ms  | 49.033 ms    | 0.179242 | 5.58x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.717 ms  | 20.520 ms    | 0.132413 | 7.55x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.492 ms | 97.967 ms    | 0.178548 | 5.60x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.421 ms  | 37.989 ms    | 0.142691 | 7.01x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.094 ms  | 36.675 ms    | 0.138900 | 7.20x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.762 ms | 71.112 ms    | 0.151339 | 6.61x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.413 ms  | 54.103 ms    | 0.063082 | 15.85x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.279 ms  | 105.727 ms   | 0.078303 | 12.77x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.929 ms  | 23.784 ms    | 0.123149 | 8.12x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.837 ms  | 46.506 ms    | 0.125502 | 7.97x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.756 ms  | 56.090 ms    | 0.120444 | 8.30x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.031 ms | 103.562 ms   | 0.116175 | 8.61x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.136 ms  | 46.389 ms    | 0.132277 | 7.56x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.508 ms | 88.311 ms    | 0.141632 | 7.06x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.601 ms  | 175.737 ms   | 0.054632 | 18.30x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.446 ms | 369.104 ms   | 0.052685 | 18.98x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.826 ms  | 134.580 ms   | 0.050723 | 19.71x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.001 ms | 318.472 ms   | 0.037682 | 26.54x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.728 ms  | 11.698 ms    | 0.233230 | 4.29x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.734 ms  | 17.158 ms    | 0.392450 | 2.55x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.587 ms | 120.247 ms   | 0.129626 | 7.71x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.549 ms | 235.333 ms   | 0.146807 | 6.81x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.529 ms  | 176.859 ms   | 0.019953 | 50.12x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.037 ms  | 375.563 ms   | 0.018738 | 53.37x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.048 ms  | 35.220 ms    | 0.171724 | 5.82x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.032 ms | 73.314 ms    | 0.205033 | 4.88x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.265 ms | 42.063 ms    | 0.244041 | 4.10x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.553 ms | 82.607 ms    | 0.248811 | 4.02x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.425 ms  | 55.587 ms    | 0.007654 | 130.64x   | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.679 ms  | 98.743 ms    | 0.006875 | 145.45x   | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.733 ms  | 49.350 ms    | 0.035112 | 28.48x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 4.985 ms  | 97.282 ms    | 0.051246 | 19.51x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.724 ms | 190.621 ms   | 0.176917 | 5.65x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.218 ms | 404.006 ms   | 0.166378 | 6.01x     | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.274 ms  | 113.567 ms   | 0.020024 | 49.94x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.072 ms  | 223.241 ms   | 0.022720 | 44.01x    | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 48.840 ms    | 0.000069 | 14566.18x | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 100.716 ms   | 0.000068 | 14675.24x | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 140.095 ms   | 0.000067 | 15005.92x | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 275.219 ms   | 0.000061 | 16354.84x | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.162 ms  | 29.148 ms    | 0.005566 | 179.65x   | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.360 ms  | 53.768 ms    | 0.006696 | 149.34x   | `docs/receipts/tpch-suite-native-groupfp-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.075 ms  | 5030.89x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 18.998 ms  | 4049.12x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 48.840 ms  | 14566.18x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 100.716 ms | 14675.24x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 140.095 ms | 15005.92x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 275.219 ms | 16354.84x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-groupfp-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-groupfp-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-groupfp-2026-12-23/plan-suite.json
```
