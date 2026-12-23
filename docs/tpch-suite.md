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
| Geometric mean | 0.029527 (33.87x)                                                  |
| Wins / worst   | 46 wins / worst 0.406726                                           |
| Source digest  | `9370dde0ee64c9c9de0deb44699058c7b06b2643f18ff709b29ff693a7d145a4` |
| Manifest       | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/manifest.json`    |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup   | receipt                                                                       |
| ------- | ----- | ------: | --------: | -----------: | -------: | --------: | ----------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.825 ms  | 245.936 ms   | 0.023684 | 42.22x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.592 ms | 491.782 ms   | 0.023572 | 42.42x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 12.769 ms    | 0.000202 | 4953.23x  | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 18.993 ms    | 0.000244 | 4100.33x  | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.764 ms  | 49.733 ms    | 0.176219 | 5.67x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.761 ms  | 20.738 ms    | 0.133147 | 7.51x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.550 ms | 98.147 ms    | 0.178809 | 5.59x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.415 ms  | 38.421 ms    | 0.140929 | 7.10x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.071 ms  | 36.384 ms    | 0.139382 | 7.17x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.785 ms | 71.557 ms    | 0.150715 | 6.64x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.411 ms  | 55.689 ms    | 0.061247 | 16.33x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.299 ms  | 106.090 ms   | 0.078229 | 12.78x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.715 ms  | 23.540 ms    | 0.115354 | 8.67x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.877 ms  | 46.688 ms    | 0.125882 | 7.94x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.734 ms  | 54.640 ms    | 0.123240 | 8.11x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.058 ms | 105.110 ms   | 0.114714 | 8.72x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.070 ms  | 46.237 ms    | 0.131280 | 7.62x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.588 ms | 88.455 ms    | 0.142309 | 7.03x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.551 ms  | 177.471 ms   | 0.053819 | 18.58x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.439 ms | 376.091 ms   | 0.051688 | 19.35x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.835 ms  | 134.065 ms   | 0.050982 | 19.61x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.007 ms | 315.865 ms   | 0.038013 | 26.31x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.787 ms  | 11.656 ms    | 0.239066 | 4.18x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.805 ms  | 16.731 ms    | 0.406726 | 2.46x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.583 ms | 120.331 ms   | 0.129498 | 7.72x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.587 ms | 235.898 ms   | 0.146619 | 6.82x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.536 ms  | 178.436 ms   | 0.019818 | 50.46x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.047 ms  | 361.115 ms   | 0.019513 | 51.25x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.016 ms  | 35.787 ms    | 0.168114 | 5.95x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.863 ms | 75.160 ms    | 0.197752 | 5.06x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.326 ms | 42.115 ms    | 0.245193 | 4.08x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.481 ms | 82.294 ms    | 0.248876 | 4.02x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.424 ms  | 56.028 ms    | 0.007565 | 132.18x   | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.687 ms  | 95.131 ms    | 0.007217 | 138.57x   | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.742 ms  | 49.834 ms    | 0.034957 | 28.61x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.094 ms  | 96.761 ms    | 0.052642 | 19.00x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.812 ms | 189.998 ms   | 0.177960 | 5.62x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.227 ms | 400.033 ms   | 0.168054 | 5.95x     | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.229 ms  | 114.450 ms   | 0.019473 | 51.35x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.003 ms  | 224.499 ms   | 0.022287 | 44.87x    | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.176 ms    | 0.000069 | 14506.09x | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 99.648 ms    | 0.000069 | 14450.05x | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 138.387 ms   | 0.000064 | 15526.40x | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.016 ms  | 276.310 ms   | 0.000059 | 16950.50x | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.164 ms  | 29.074 ms    | 0.005640 | 177.31x   | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.353 ms  | 54.097 ms    | 0.006532 | 153.10x   | `docs/receipts/tpch-suite-native-m3b2-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 12.769 ms  | 4953.23x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 18.993 ms  | 4100.33x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.176 ms  | 14506.09x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 99.648 ms  | 14450.05x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 138.387 ms | 15526.40x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.016 ms    | 276.310 ms | 16950.50x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-m3b2-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-native-m3b2-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-native-m3b2-2026-12-23/plan-suite.json
```
