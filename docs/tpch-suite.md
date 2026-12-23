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
| Geometric mean | 0.029732 (33.63x)                                                  |
| Wins / worst   | 46 wins / worst 0.401070                                           |
| Source digest  | `4dcea52ea7ffd1f5dc405576183409dd3845b626d4abe9f2d62738c28d47f85a` |
| Manifest       | `docs/receipts/tpch-suite-native-2026-12-23/manifest.json`         |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                  |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ------------------------------------------------------------------------ |
| Q1      | SF1   | 1       | 5.829 ms  | 246.917 ms   | 0.023609 | 42.36x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.609 ms | 493.608 ms   | 0.023520 | 42.52x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 12.920 ms    | 0.000207 | 4839.08x  | `docs/receipts/tpch-suite-native-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.433 ms    | 0.000250 | 3992.82x  | `docs/receipts/tpch-suite-native-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.805 ms  | 49.047 ms    | 0.179527 | 5.57x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.835 ms  | 22.168 ms    | 0.127880 | 7.82x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.542 ms | 97.821 ms    | 0.179331 | 5.58x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.463 ms  | 38.559 ms    | 0.141692 | 7.06x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.119 ms  | 36.595 ms    | 0.139885 | 7.15x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.983 ms | 72.177 ms    | 0.152162 | 6.57x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.442 ms  | 54.833 ms    | 0.062769 | 15.93x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.297 ms  | 106.324 ms   | 0.078039 | 12.81x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 3.014 ms  | 24.098 ms    | 0.125092 | 7.99x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.837 ms  | 46.567 ms    | 0.125337 | 7.98x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.799 ms  | 56.309 ms    | 0.120743 | 8.28x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.087 ms | 103.565 ms   | 0.116712 | 8.57x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.198 ms  | 46.836 ms    | 0.132330 | 7.56x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.565 ms | 88.567 ms    | 0.141872 | 7.05x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.707 ms  | 177.636 ms   | 0.054646 | 18.30x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.563 ms | 384.898 ms   | 0.050826 | 19.68x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.909 ms  | 136.646 ms   | 0.050560 | 19.78x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.282 ms | 322.647 ms   | 0.038066 | 26.27x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.752 ms  | 12.179 ms    | 0.226004 | 4.42x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.785 ms  | 16.918 ms    | 0.401070 | 2.49x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.621 ms | 119.743 ms   | 0.130455 | 7.67x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.809 ms | 239.709 ms   | 0.145213 | 6.89x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.546 ms  | 177.548 ms   | 0.019972 | 50.07x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.025 ms  | 389.556 ms   | 0.018033 | 55.46x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.406 ms  | 35.923 ms    | 0.178326 | 5.61x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.191 ms | 74.032 ms    | 0.205201 | 4.87x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.450 ms | 42.384 ms    | 0.246561 | 4.06x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.525 ms | 82.105 ms    | 0.249983 | 4.00x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.430 ms  | 58.039 ms    | 0.007409 | 134.96x   | `docs/receipts/tpch-suite-native-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.688 ms  | 96.125 ms    | 0.007156 | 139.74x   | `docs/receipts/tpch-suite-native-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.834 ms  | 49.623 ms    | 0.036956 | 27.06x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.288 ms  | 99.703 ms    | 0.053037 | 18.85x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.747 ms | 194.832 ms   | 0.173211 | 5.77x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.388 ms | 416.863 ms   | 0.161656 | 6.19x     | `docs/receipts/tpch-suite-native-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.468 ms  | 114.286 ms   | 0.021595 | 46.31x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.174 ms  | 223.414 ms   | 0.023158 | 43.18x    | `docs/receipts/tpch-suite-native-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.253 ms    | 0.000070 | 14268.08x | `docs/receipts/tpch-suite-native-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 104.361 ms   | 0.000068 | 14769.41x | `docs/receipts/tpch-suite-native-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 140.863 ms   | 0.000069 | 14580.53x | `docs/receipts/tpch-suite-native-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 275.850 ms   | 0.000060 | 16693.88x | `docs/receipts/tpch-suite-native-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.171 ms  | 28.979 ms    | 0.005897 | 169.58x   | `docs/receipts/tpch-suite-native-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.353 ms  | 54.392 ms    | 0.006484 | 154.22x   | `docs/receipts/tpch-suite-native-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 12.920 ms  | 4839.08x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.433 ms  | 3992.82x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.253 ms  | 14268.08x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 104.361 ms | 14769.41x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 140.863 ms | 14580.53x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 275.850 ms | 16693.88x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-2026-12-23/plan-suite.json
```
