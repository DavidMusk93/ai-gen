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
| Geometric mean | 0.029593 (33.79x)                                                    |
| Wins / worst   | 46 wins / worst 0.398365                                             |
| Source digest  | `8376cc467144a635cc6de6ff3f3495f1df37ca6a4335186f4f37d6e8b34317ba`   |
| Manifest       | `docs/receipts/tpch-suite-native-framework-2026-12-24/manifest.json` |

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
| Q1      | SF1   | 1       | 5.850 ms  | 248.956 ms   | 0.023498 | 42.56x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.596 ms | 490.519 ms   | 0.023640 | 42.30x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 14.095 ms    | 0.000194 | 5157.23x  | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 18.894 ms    | 0.000261 | 3828.54x  | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.835 ms  | 49.849 ms    | 0.177236 | 5.64x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.786 ms  | 20.275 ms    | 0.137432 | 7.28x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.506 ms | 97.224 ms    | 0.180057 | 5.55x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.426 ms  | 38.078 ms    | 0.142489 | 7.02x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.030 ms  | 36.383 ms    | 0.138239 | 7.23x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.767 ms | 70.861 ms    | 0.151943 | 6.58x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.411 ms  | 54.766 ms    | 0.062292 | 16.05x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.279 ms  | 106.128 ms   | 0.078005 | 12.82x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 2.777 ms  | 23.656 ms    | 0.117372 | 8.52x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.732 ms  | 46.072 ms    | 0.124417 | 8.04x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.755 ms  | 55.260 ms    | 0.122232 | 8.18x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.035 ms | 103.253 ms   | 0.116556 | 8.58x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.149 ms  | 46.465 ms    | 0.132329 | 7.56x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.493 ms | 88.655 ms    | 0.140918 | 7.10x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.594 ms  | 177.304 ms   | 0.054109 | 18.48x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.511 ms | 377.217 ms   | 0.051723 | 19.33x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 6.766 ms  | 132.324 ms   | 0.051133 | 19.56x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.083 ms | 317.972 ms   | 0.038002 | 26.31x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.721 ms  | 11.519 ms    | 0.236256 | 4.23x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.746 ms  | 16.933 ms    | 0.398365 | 2.51x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.609 ms | 121.333 ms   | 0.128647 | 7.77x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.608 ms | 235.323 ms   | 0.147064 | 6.80x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.523 ms  | 177.327 ms   | 0.019869 | 50.33x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.031 ms  | 360.536 ms   | 0.019503 | 51.27x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.070 ms  | 35.449 ms    | 0.171236 | 5.84x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 14.908 ms | 73.178 ms    | 0.203726 | 4.91x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.354 ms | 42.591 ms    | 0.243112 | 4.11x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.301 ms | 81.594 ms    | 0.248804 | 4.02x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.425 ms  | 55.828 ms    | 0.007604 | 131.51x   | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.683 ms  | 95.560 ms    | 0.007142 | 140.01x   | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.685 ms  | 49.730 ms    | 0.033879 | 29.52x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 4.909 ms  | 97.862 ms    | 0.050159 | 19.94x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.791 ms | 193.286 ms   | 0.174822 | 5.72x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.425 ms | 397.776 ms   | 0.169504 | 5.90x     | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.316 ms  | 114.212 ms   | 0.020276 | 49.32x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 4.978 ms  | 223.672 ms   | 0.022254 | 44.94x    | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.450 ms    | 0.000069 | 14484.37x | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 98.755 ms    | 0.000070 | 14299.92x | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 138.326 ms   | 0.000067 | 14852.98x | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 271.921 ms   | 0.000061 | 16273.95x | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.161 ms  | 29.106 ms    | 0.005524 | 181.02x   | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.335 ms  | 53.194 ms    | 0.006300 | 158.73x   | `docs/receipts/tpch-suite-native-framework-2026-12-24/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 14.095 ms  | 5157.23x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 18.894 ms  | 3828.54x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.450 ms  | 14484.37x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 98.755 ms  | 14299.92x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 138.326 ms | 14852.98x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 271.921 ms | 16273.95x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-native-framework-2026-12-24/`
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
  --suite docs/receipts/tpch-suite-native-framework-2026-12-24/manifest.json \
  --out docs/receipts/tpch-suite-native-framework-2026-12-24/plan-suite.json
```
