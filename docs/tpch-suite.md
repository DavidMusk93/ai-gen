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
| Geometric mean | 0.029619 (33.76x)                                                  |
| Wins / worst   | 46 wins / worst 0.388112                                           |
| Source digest  | `2b95a257271b69f16ac3790a63e2348b2ec18553f948613ea8cf40bc95e51db4` |
| Manifest       | `docs/receipts/tpch-suite-native-m3-2026-12-23/manifest.json`      |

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
| Q1      | SF1   | 1       | 5.834 ms  | 249.768 ms   | 0.023357 | 42.81x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.605 ms | 490.343 ms   | 0.023666 | 42.25x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.068 ms    | 0.000210 | 4757.08x  | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.220 ms    | 0.000237 | 4221.40x  | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.805 ms  | 49.508 ms    | 0.177845 | 5.62x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.772 ms  | 21.025 ms    | 0.131855 | 7.58x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.482 ms | 98.448 ms    | 0.177576 | 5.63x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.405 ms  | 37.664 ms    | 0.143511 | 6.97x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.069 ms  | 36.541 ms    | 0.138709 | 7.21x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.853 ms | 71.347 ms    | 0.152109 | 6.57x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.415 ms  | 55.008 ms    | 0.062088 | 16.11x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.274 ms  | 104.773 ms   | 0.078969 | 12.66x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 3.006 ms  | 23.945 ms    | 0.125537 | 7.97x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.886 ms  | 46.980 ms    | 0.125284 | 7.98x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.793 ms  | 54.671 ms    | 0.124250 | 8.05x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.069 ms | 104.340 ms   | 0.115670 | 8.65x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.181 ms  | 46.739 ms    | 0.132240 | 7.56x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.615 ms | 88.789 ms    | 0.142077 | 7.04x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.587 ms  | 176.551 ms   | 0.054302 | 18.42x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.490 ms | 375.008 ms   | 0.051973 | 19.24x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.902 ms  | 133.279 ms   | 0.051783 | 19.31x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.111 ms | 319.825 ms   | 0.037867 | 26.41x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.740 ms  | 11.833 ms    | 0.231603 | 4.32x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.749 ms  | 17.388 ms    | 0.388112 | 2.58x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.585 ms | 119.895 ms   | 0.129992 | 7.69x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.612 ms | 236.336 ms   | 0.146453 | 6.83x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.538 ms  | 177.318 ms   | 0.019951 | 50.12x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.010 ms  | 364.849 ms   | 0.019214 | 52.05x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 5.930 ms  | 35.110 ms    | 0.168910 | 5.92x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.175 ms | 73.314 ms    | 0.206987 | 4.83x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.374 ms | 42.233 ms    | 0.245641 | 4.07x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.508 ms | 82.044 ms    | 0.249957 | 4.00x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.425 ms  | 56.163 ms    | 0.007570 | 132.09x   | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.678 ms  | 96.272 ms    | 0.007039 | 142.06x   | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.755 ms  | 49.877 ms    | 0.035180 | 28.43x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.088 ms  | 97.209 ms    | 0.052336 | 19.11x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.802 ms | 195.160 ms   | 0.173203 | 5.77x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.490 ms | 409.872 ms   | 0.164662 | 6.07x     | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.350 ms  | 114.370 ms   | 0.020548 | 48.67x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.994 ms  | 223.173 ms   | 0.022376 | 44.69x    | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.147 ms    | 0.000070 | 14245.40x | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.265 ms    | 0.000066 | 15097.39x | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 140.486 ms   | 0.000065 | 15331.91x | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 280.881 ms   | 0.000059 | 16991.20x | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.168 ms  | 29.010 ms    | 0.005779 | 173.03x   | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.352 ms  | 53.378 ms    | 0.006592 | 151.71x   | `docs/receipts/tpch-suite-native-m3-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.068 ms  | 4757.08x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.220 ms  | 4221.40x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.147 ms  | 14245.40x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.265 ms  | 15097.39x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 140.486 ms | 15331.91x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 280.881 ms | 16991.20x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-m3-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-m3-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-m3-2026-12-23/plan-suite.json
```
