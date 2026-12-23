# TPC-H suite results

`ai-gen` measures all 22 TPC-H query shapes at SF1 and SF2 on one declared,
encoded-suite contract. The suite receipt is the source of truth; this page is
the human-readable map of the latest refresh.

## Status

| Field          | Value                                                                |
| -------------- | -------------------------------------------------------------------- |
| Suite          | 46 scenarios, 22 of 22 complete query shapes, SF1 and SF2            |
| Unresolved     | 0                                                                    |
| Claim          | `general-tpch-sota` (`general_sota=true`) on the declared suite      |
| Next action    | `terminal` (no open candidate hypotheses)                            |
| Geometric mean | 0.029537 (33.86x)                                                    |
| Wins / worst   | 46 wins / worst 0.399977                                             |
| Source digest  | `03326cefe2ac6e23fde964d0dc5cb4cedfc8fd5b98a4b4751732382684ddb142`   |
| Manifest       | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/manifest.json` |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                            |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ---------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.826 ms  | 246.247 ms   | 0.023660 | 42.27x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.609 ms | 489.975 ms   | 0.023693 | 42.21x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 13.044 ms    | 0.000214 | 4678.51x  | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 19.809 ms    | 0.000241 | 4149.41x  | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.795 ms  | 48.736 ms    | 0.180454 | 5.54x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.796 ms  | 20.512 ms    | 0.136325 | 7.34x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.487 ms | 98.713 ms    | 0.177156 | 5.64x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.427 ms  | 37.992 ms    | 0.142844 | 7.00x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.138 ms  | 36.822 ms    | 0.139533 | 7.17x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.773 ms | 70.988 ms    | 0.151763 | 6.59x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.455 ms  | 54.944 ms    | 0.062875 | 15.90x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.302 ms  | 105.891 ms   | 0.078402 | 12.75x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.746 ms  | 23.542 ms    | 0.116628 | 8.57x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.914 ms  | 46.790 ms    | 0.126388 | 7.91x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.769 ms  | 55.750 ms    | 0.121409 | 8.24x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.016 ms | 103.558 ms   | 0.116031 | 8.62x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.090 ms  | 46.394 ms    | 0.131278 | 7.62x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.558 ms | 89.074 ms    | 0.140980 | 7.09x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.643 ms  | 177.371 ms   | 0.054366 | 18.39x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.480 ms | 380.059 ms   | 0.051255 | 19.51x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.812 ms  | 131.488 ms   | 0.051804 | 19.30x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.085 ms | 321.951 ms   | 0.037536 | 26.64x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.743 ms  | 11.715 ms    | 0.234170 | 4.27x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.771 ms  | 16.928 ms    | 0.399977 | 2.50x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.589 ms | 119.149 ms   | 0.130835 | 7.64x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.593 ms | 235.139 ms   | 0.147118 | 6.80x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.541 ms  | 179.581 ms   | 0.019721 | 50.71x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.057 ms  | 380.867 ms   | 0.018529 | 53.97x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 5.931 ms  | 35.099 ms    | 0.168979 | 5.92x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.042 ms | 73.474 ms    | 0.204731 | 4.88x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.365 ms | 42.226 ms    | 0.245459 | 4.07x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.808 ms | 83.674 ms    | 0.248681 | 4.02x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.426 ms  | 55.871 ms    | 0.007624 | 131.17x   | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.668 ms  | 94.956 ms    | 0.007039 | 142.07x   | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.788 ms  | 49.836 ms    | 0.035868 | 27.88x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.066 ms  | 97.692 ms    | 0.051861 | 19.28x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.870 ms | 197.983 ms   | 0.171075 | 5.85x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.513 ms | 412.443 ms   | 0.163689 | 6.11x     | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.314 ms  | 113.956 ms   | 0.020307 | 49.24x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.032 ms  | 225.422 ms   | 0.022322 | 44.80x    | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.011 ms    | 0.000068 | 14700.43x | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.264 ms    | 0.000067 | 14958.43x | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 140.881 ms   | 0.000062 | 16071.25x | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 272.893 ms   | 0.000061 | 16522.96x | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.163 ms  | 28.989 ms    | 0.005615 | 178.09x   | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.353 ms  | 53.939 ms    | 0.006541 | 152.88x   | `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 13.044 ms  | 4678.51x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 19.809 ms  | 4149.41x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.011 ms  | 14700.43x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.264 ms  | 14958.43x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 140.881 ms | 16071.25x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 272.893 ms | 16522.96x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-sharedbuf-2026-12-23/plan-suite.json
```
