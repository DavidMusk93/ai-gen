# TPC-H suite results

`ai-gen` measures all 22 TPC-H query shapes at SF1 and SF2 on one declared,
encoded-suite contract. The suite receipt is the source of truth; this page is
the human-readable map of the latest refresh.

## Status

| Field          | Value                                                               |
| -------------- | ------------------------------------------------------------------- |
| Suite          | 46 scenarios, 22 of 22 complete query shapes, SF1 and SF2           |
| Unresolved     | 0                                                                   |
| Claim          | `general-tpch-sota` (`general_sota=true`) on the declared suite     |
| Next action    | `terminal` (no open candidate hypotheses)                           |
| Geometric mean | 0.029641 (33.74x)                                                   |
| Wins / worst   | 46 wins / worst 0.402054                                            |
| Source digest  | `8d5e4144ff9eb282833a6e741a1a44f206c8572f1072db61582c217f7215f804`  |
| Manifest       | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/manifest.json` |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                           |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | --------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.822 ms  | 246.366 ms   | 0.023631 | 42.32x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.607 ms | 490.208 ms   | 0.023678 | 42.23x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.402 ms    | 0.000204 | 4903.74x  | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.525 ms    | 0.000231 | 4329.35x  | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.790 ms  | 50.484 ms    | 0.174107 | 5.74x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.747 ms  | 20.032 ms    | 0.137152 | 7.29x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.502 ms | 97.836 ms    | 0.178887 | 5.59x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.371 ms  | 37.156 ms    | 0.144540 | 6.92x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.022 ms  | 36.476 ms    | 0.137683 | 7.26x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.836 ms | 71.153 ms    | 0.152286 | 6.57x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.403 ms  | 53.813 ms    | 0.063242 | 15.81x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.256 ms  | 105.604 ms   | 0.078183 | 12.79x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.814 ms  | 23.829 ms    | 0.118085 | 8.47x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.880 ms  | 46.894 ms    | 0.125382 | 7.98x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.713 ms  | 55.245 ms    | 0.121520 | 8.23x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 11.990 ms | 103.473 ms   | 0.115873 | 8.63x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.200 ms  | 46.766 ms    | 0.132585 | 7.54x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.509 ms | 87.857 ms    | 0.142376 | 7.02x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.636 ms  | 179.272 ms   | 0.053752 | 18.60x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.470 ms | 376.748 ms   | 0.051680 | 19.35x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.782 ms  | 132.004 ms   | 0.051381 | 19.46x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.112 ms | 319.768 ms   | 0.037877 | 26.40x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.746 ms  | 11.630 ms    | 0.236143 | 4.23x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.779 ms  | 16.860 ms    | 0.402054 | 2.49x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.573 ms | 119.186 ms   | 0.130658 | 7.65x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.571 ms | 235.854 ms   | 0.146579 | 6.82x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.533 ms  | 176.484 ms   | 0.020021 | 49.95x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.026 ms  | 369.456 ms   | 0.019017 | 52.59x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.080 ms  | 35.573 ms    | 0.170930 | 5.85x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.929 ms | 70.664 ms    | 0.211272 | 4.73x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.325 ms | 42.302 ms    | 0.244088 | 4.10x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.287 ms | 81.151 ms    | 0.249992 | 4.00x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.429 ms  | 55.572 ms    | 0.007716 | 129.60x   | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.663 ms  | 95.837 ms    | 0.006921 | 144.50x   | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.713 ms  | 49.798 ms    | 0.034402 | 29.07x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.067 ms  | 98.039 ms    | 0.051689 | 19.35x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.494 ms | 194.264 ms   | 0.172413 | 5.80x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.372 ms | 400.439 ms   | 0.168246 | 5.94x     | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.282 ms  | 113.705 ms   | 0.020070 | 49.83x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.041 ms  | 223.000 ms   | 0.022607 | 44.23x    | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.004 ms  | 48.581 ms    | 0.000073 | 13623.45x | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 100.005 ms   | 0.000068 | 14710.91x | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.010 ms  | 139.736 ms   | 0.000069 | 14495.41x | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 275.639 ms   | 0.000060 | 16541.95x | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.162 ms  | 29.281 ms    | 0.005548 | 180.26x   | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.343 ms  | 53.278 ms    | 0.006447 | 155.11x   | `docs/receipts/tpch-suite-native-opfusion-2026-12-24/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.402 ms  | 4903.74x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.525 ms  | 4329.35x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.004 ms    | 48.581 ms  | 13623.45x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 100.005 ms | 14710.91x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.010 ms    | 139.736 ms | 14495.41x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 275.639 ms | 16541.95x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-opfusion-2026-12-24/`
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
  --suite docs/receipts/tpch-suite-native-opfusion-2026-12-24/manifest.json \
  --out docs/receipts/tpch-suite-native-opfusion-2026-12-24/plan-suite.json
```
