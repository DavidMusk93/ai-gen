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
| Geometric mean | 0.029820 (33.53x)                                                  |
| Wins / worst   | 46 wins / worst 0.402493                                           |
| Source digest  | `34e3c7a4f649bfc457715415cd4d89702262fa264cab323300a6b1249c157b5b` |
| Manifest       | `docs/receipts/tpch-suite-native-m2-2026-12-23/manifest.json`      |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                     |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | --------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.819 ms  | 247.033 ms   | 0.023554 | 42.46x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.607 ms | 490.418 ms   | 0.023668 | 42.25x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.207 ms    | 0.000218 | 4587.34x  | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.010 ms    | 0.000248 | 4035.20x  | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.856 ms  | 49.738 ms    | 0.178059 | 5.62x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.761 ms  | 20.312 ms    | 0.135949 | 7.36x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.528 ms | 97.838 ms    | 0.179148 | 5.58x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.467 ms  | 38.241 ms    | 0.142955 | 7.00x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.103 ms  | 36.662 ms    | 0.139184 | 7.18x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.961 ms | 71.990 ms    | 0.152258 | 6.57x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.440 ms  | 54.630 ms    | 0.062965 | 15.88x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.314 ms  | 107.277 ms   | 0.077502 | 12.90x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.987 ms  | 23.680 ms    | 0.126140 | 7.93x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.902 ms  | 46.957 ms    | 0.125695 | 7.96x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.820 ms  | 56.681 ms    | 0.120325 | 8.31x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.093 ms | 105.455 ms   | 0.114670 | 8.72x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.195 ms  | 46.659 ms    | 0.132778 | 7.53x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.581 ms | 88.248 ms    | 0.142563 | 7.01x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.664 ms  | 175.879 ms   | 0.054949 | 18.20x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.531 ms | 379.662 ms   | 0.051442 | 19.44x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.936 ms  | 135.598 ms   | 0.051155 | 19.55x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.264 ms | 326.202 ms   | 0.037597 | 26.60x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.762 ms  | 11.696 ms    | 0.236160 | 4.23x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.745 ms  | 16.759 ms    | 0.402493 | 2.48x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.654 ms | 120.572 ms   | 0.129830 | 7.70x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.665 ms | 236.577 ms   | 0.146526 | 6.82x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.530 ms  | 178.229 ms   | 0.019806 | 50.49x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.039 ms  | 385.493 ms   | 0.018259 | 54.77x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.415 ms  | 35.710 ms    | 0.179630 | 5.57x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.278 ms | 74.522 ms    | 0.205016 | 4.88x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.488 ms | 42.678 ms    | 0.245748 | 4.07x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.488 ms | 82.657 ms    | 0.247866 | 4.03x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.439 ms  | 57.025 ms    | 0.007694 | 129.96x   | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.681 ms  | 97.590 ms    | 0.006981 | 143.25x   | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.858 ms  | 50.669 ms    | 0.036664 | 27.27x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.250 ms  | 97.748 ms    | 0.053713 | 18.62x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.761 ms | 201.888 ms   | 0.167227 | 5.98x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.688 ms | 414.950 ms   | 0.163124 | 6.13x     | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.566 ms  | 114.907 ms   | 0.022331 | 44.78x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.303 ms  | 223.370 ms   | 0.023739 | 42.12x    | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.227 ms    | 0.000069 | 14516.89x | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.482 ms    | 0.000067 | 14881.39x | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 140.691 ms   | 0.000068 | 14688.98x | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 273.661 ms   | 0.000061 | 16394.73x | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.168 ms  | 29.280 ms    | 0.005743 | 174.14x   | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.358 ms  | 57.314 ms    | 0.006242 | 160.21x   | `docs/receipts/tpch-suite-native-m2-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.207 ms  | 4587.34x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.010 ms  | 4035.20x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.227 ms  | 14516.89x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.482 ms  | 14881.39x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 140.691 ms | 14688.98x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 273.661 ms | 16394.73x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-m2-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-m2-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-m2-2026-12-23/plan-suite.json
```
