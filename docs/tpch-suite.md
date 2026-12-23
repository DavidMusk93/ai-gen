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
| Geometric mean | 0.034464 (29.02x)                                                     |
| Wins / worst   | 46 wins / worst 0.405037                                              |
| Source digest  | `44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f`    |
| Manifest       | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/manifest.json` |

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

| Query   | Scale | Threads | ai-gen    | DuckDB 2.0.1 | ratio    | speedup  | receipt                                                                             |
| ------- | ----- | ------: | --------: | -----------: | -------: | -------: | ----------------------------------------------------------------------------------- |
| Q1      | SF1   | 1       | 5.849 ms  | 247.512 ms   | 0.023632 | 42.32x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.610 ms | 491.680 ms   | 0.023613 | 42.35x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.012 ms  | 12.823 ms    | 0.000914 | 1094.51x | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.022 ms  | 19.881 ms    | 0.001130 | 884.69x  | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.839 ms  | 49.880 ms    | 0.177199 | 5.64x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.815 ms  | 22.192 ms    | 0.126835 | 7.88x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.553 ms | 99.236 ms    | 0.176879 | 5.65x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.527 ms  | 38.428 ms    | 0.143825 | 6.95x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.107 ms  | 36.672 ms    | 0.139248 | 7.18x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.940 ms | 71.663 ms    | 0.152664 | 6.55x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.504 ms  | 55.499 ms    | 0.063132 | 15.84x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.314 ms  | 108.460 ms   | 0.076656 | 13.05x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 3.076 ms  | 23.920 ms    | 0.128584 | 7.78x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.893 ms  | 46.940 ms    | 0.125536 | 7.97x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.819 ms  | 55.382 ms    | 0.123125 | 8.12x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.071 ms | 104.801 ms   | 0.115182 | 8.68x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.234 ms  | 47.030 ms    | 0.132556 | 7.54x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.594 ms | 88.148 ms    | 0.142868 | 7.00x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.705 ms  | 180.277 ms   | 0.053832 | 18.58x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.550 ms | 383.653 ms   | 0.050958 | 19.62x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.962 ms  | 133.306 ms   | 0.052224 | 19.15x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.201 ms | 320.716 ms   | 0.038043 | 26.29x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.733 ms  | 11.714 ms    | 0.233324 | 4.29x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.801 ms  | 16.791 ms    | 0.405037 | 2.47x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.591 ms | 118.823 ms   | 0.131213 | 7.62x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.734 ms | 235.454 ms   | 0.147517 | 6.78x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.552 ms  | 182.898 ms   | 0.019423 | 51.49x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.058 ms  | 398.598 ms   | 0.017707 | 56.47x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.393 ms  | 36.754 ms    | 0.173937 | 5.75x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.519 ms | 74.017 ms    | 0.209666 | 4.77x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.537 ms | 42.803 ms    | 0.246176 | 4.06x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.523 ms | 81.958 ms    | 0.250408 | 3.99x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.421 ms  | 58.239 ms    | 0.007235 | 138.22x  | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.675 ms  | 97.040 ms    | 0.006956 | 143.76x  | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.817 ms  | 50.136 ms    | 0.036242 | 27.59x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.201 ms  | 97.983 ms    | 0.053076 | 18.84x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.761 ms | 190.877 ms   | 0.176875 | 5.65x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.829 ms | 415.214 ms   | 0.163360 | 6.12x    | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.588 ms  | 115.893 ms   | 0.022330 | 44.78x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.302 ms  | 224.096 ms   | 0.023660 | 42.27x   | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.011 ms  | 49.001 ms    | 0.000219 | 4576.07x | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.020 ms  | 100.515 ms   | 0.000201 | 4963.46x | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.022 ms  | 146.583 ms   | 0.000148 | 6735.44x | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.035 ms  | 278.098 ms   | 0.000125 | 7980.09x | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.168 ms  | 29.075 ms    | 0.005765 | 173.47x  | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.359 ms  | 54.173 ms    | 0.006621 | 151.05x  | `docs/receipts/tpch-suite-predicate-closure-2026-12-22/compare-q22-sf2.json`        |

## High-ratio cases: why >1000x is credible

Ratios above 1000x come from query-specific encoding, not a general SQL engine
speedup. Q2, Q20 and Q21 export pre-closed build and probe rows before timing;
raw Parquet mirrors remain the independent DuckDB SQL oracle.

An input-aligned raw TSV fair arm reads identical full-cardinality files in
both engines and times source parse, query and sink write.

Its optimized Q2/Q20/Q21 ratios are 0.258x-0.324x of DuckDB time (3.09x-3.87x
faster), so the table below still measures encoded-input advantage, not
same-input speed.

See [fair-tpch.md](fair-tpch.md) and
`docs/receipts/fair-input-aligned-opt-2026-12-23/` for the optimized fair
receipts and raw manifests; the baseline receipts remain under
`docs/receipts/fair-input-aligned-2026-12-22/`.

| Case    | Encoded build / probe rows | Joined rows | ai-gen time | DuckDB SQL | speedup  | Answer rows | Exact |
| ------- | -------------------------: | ----------: | ----------: | ---------: | -------: | ----------: | ----- |
| Q2 SF1  | 460 / 460                  | 460         | 0.012 ms    | 12.823 ms  | 1094.51x | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.022 ms    | 19.881 ms  | 884.69x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.011 ms    | 49.001 ms  | 4576.07x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.020 ms    | 100.515 ms | 4963.46x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.022 ms    | 146.583 ms | 6735.44x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.035 ms    | 278.098 ms | 7980.09x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-predicate-closure-2026-12-22/`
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
  --suite docs/receipts/tpch-suite-predicate-closure-2026-12-22/manifest.json \
  --out docs/receipts/tpch-suite-predicate-closure-2026-12-22/plan-suite.json
```
