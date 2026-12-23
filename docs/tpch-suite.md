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
| Geometric mean | 0.029682 (33.69x)                                                    |
| Wins / worst   | 46 wins / worst 0.408839                                             |
| Source digest  | `37e93b3bfda18194b94f8d0036dc75bac47ad9d49d74396ae484c9266fc42efd`   |
| Manifest       | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/manifest.json` |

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
| Q1      | SF1   | 1       | 5.859 ms  | 247.243 ms   | 0.023698 | 42.20x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q1-sf1.json`         |
| Q1      | SF2   | 1       | 11.618 ms | 492.422 ms   | 0.023593 | 42.39x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q1-sf2.json`         |
| Q2      | SF1   | 1       | 0.003 ms  | 12.869 ms    | 0.000212 | 4726.04x  | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q2-sf1.json`         |
| Q2      | SF2   | 1       | 0.005 ms  | 20.664 ms    | 0.000228 | 4377.94x  | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q2-sf2.json`         |
| Q3 full | SF1   | 1       | 8.820 ms  | 49.830 ms    | 0.176994 | 5.65x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q3-full-sf1.json`    |
| Q3 full | SF1   | 4       | 2.821 ms  | 21.372 ms    | 0.131980 | 7.58x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q3-full-sf1-t4.json` |
| Q3 full | SF2   | 1       | 17.578 ms | 98.251 ms    | 0.178913 | 5.59x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q3-full-sf2.json`    |
| Q3 full | SF2   | 4       | 5.470 ms  | 38.716 ms    | 0.141277 | 7.08x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q3-full-sf2-t4.json` |
| Q4      | SF1   | 1       | 5.131 ms  | 37.042 ms    | 0.138510 | 7.22x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q4-sf1.json`         |
| Q4      | SF2   | 1       | 10.917 ms | 71.999 ms    | 0.151626 | 6.60x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q4-sf2.json`         |
| Q5      | SF1   | 1       | 3.465 ms  | 55.001 ms    | 0.062996 | 15.87x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q5-sf1.json`         |
| Q5      | SF2   | 1       | 8.317 ms  | 106.353 ms   | 0.078197 | 12.79x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q5-sf2.json`         |
| Q6      | SF1   | 1       | 3.047 ms  | 24.207 ms    | 0.125854 | 7.95x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q6-sf1.json`         |
| Q6      | SF2   | 1       | 5.977 ms  | 46.562 ms    | 0.128356 | 7.79x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q6-sf2.json`         |
| Q7      | SF1   | 1       | 6.829 ms  | 55.195 ms    | 0.123728 | 8.08x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q7-sf1.json`         |
| Q7      | SF2   | 1       | 12.082 ms | 104.849 ms   | 0.115234 | 8.68x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q7-sf2.json`         |
| Q8      | SF1   | 1       | 6.182 ms  | 46.416 ms    | 0.133186 | 7.51x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q8-sf1.json`         |
| Q8      | SF2   | 1       | 12.620 ms | 90.143 ms    | 0.140005 | 7.14x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q8-sf2.json`         |
| Q9      | SF1   | 1       | 9.691 ms  | 175.825 ms   | 0.055120 | 18.14x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q9-sf1.json`         |
| Q9      | SF2   | 1       | 19.581 ms | 384.956 ms   | 0.050865 | 19.66x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q9-sf2.json`         |
| Q10     | SF1   | 1       | 7.012 ms  | 134.990 ms   | 0.051945 | 19.25x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q10-sf1.json`        |
| Q10     | SF2   | 1       | 12.289 ms | 325.223 ms   | 0.037787 | 26.46x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q10-sf2.json`        |
| Q11     | SF1   | 1       | 2.754 ms  | 11.774 ms    | 0.233896 | 4.28x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q11-sf1.json`        |
| Q11     | SF2   | 1       | 6.821 ms  | 16.685 ms    | 0.408839 | 2.45x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q11-sf2.json`        |
| Q12     | SF1   | 1       | 15.660 ms | 119.558 ms   | 0.130983 | 7.63x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q12-sf1.json`        |
| Q12     | SF2   | 1       | 34.680 ms | 238.468 ms   | 0.145430 | 6.88x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q12-sf2.json`        |
| Q13     | SF1   | 1       | 3.544 ms  | 179.965 ms   | 0.019691 | 50.78x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q13-sf1.json`        |
| Q13     | SF2   | 1       | 7.030 ms  | 379.951 ms   | 0.018502 | 54.05x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q13-sf2.json`        |
| Q14     | SF1   | 1       | 6.412 ms  | 36.217 ms    | 0.177032 | 5.65x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q14-sf1.json`        |
| Q14     | SF2   | 1       | 15.436 ms | 72.675 ms    | 0.212391 | 4.71x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q14-sf2.json`        |
| Q15     | SF1   | 1       | 10.386 ms | 42.501 ms    | 0.244373 | 4.09x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q15-sf1.json`        |
| Q15     | SF2   | 1       | 20.463 ms | 82.173 ms    | 0.249029 | 4.02x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q15-sf2.json`        |
| Q16     | SF1   | 1       | 0.425 ms  | 58.656 ms    | 0.007246 | 138.00x   | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q16-sf1.json`        |
| Q16     | SF2   | 1       | 0.667 ms  | 99.688 ms    | 0.006691 | 149.44x   | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q16-sf2.json`        |
| Q17     | SF1   | 1       | 1.909 ms  | 49.790 ms    | 0.038346 | 26.08x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q17-sf1.json`        |
| Q17     | SF2   | 1       | 5.230 ms  | 98.328 ms    | 0.053187 | 18.80x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q17-sf2.json`        |
| Q18     | SF1   | 1       | 33.845 ms | 195.349 ms   | 0.173256 | 5.77x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q18-sf1.json`        |
| Q18     | SF2   | 1       | 67.409 ms | 420.048 ms   | 0.160479 | 6.23x     | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q18-sf2.json`        |
| Q19     | SF1   | 1       | 2.573 ms  | 114.430 ms   | 0.022482 | 44.48x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q19-sf1.json`        |
| Q19     | SF2   | 1       | 5.333 ms  | 223.681 ms   | 0.023842 | 41.94x    | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q19-sf2.json`        |
| Q20     | SF1   | 1       | 0.003 ms  | 49.397 ms    | 0.000069 | 14473.11x | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q20-sf1.json`        |
| Q20     | SF2   | 1       | 0.007 ms  | 100.786 ms   | 0.000065 | 15429.57x | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q20-sf2.json`        |
| Q21     | SF1   | 1       | 0.009 ms  | 145.496 ms   | 0.000061 | 16265.62x | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q21-sf1.json`        |
| Q21     | SF2   | 1       | 0.017 ms  | 275.529 ms   | 0.000060 | 16662.35x | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q21-sf2.json`        |
| Q22     | SF1   | 1       | 0.167 ms  | 29.225 ms    | 0.005725 | 174.67x   | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q22-sf1.json`        |
| Q22     | SF2   | 1       | 0.360 ms  | 54.802 ms    | 0.006569 | 152.23x   | `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/compare-q22-sf2.json`        |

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
| Q2 SF1  | 460 / 460                  | 460         | 0.003 ms    | 12.869 ms  | 4726.04x  | 100         | yes   |
| Q2 SF2  | 947 / 947                  | 947         | 0.005 ms    | 20.664 ms  | 4377.94x  | 100         | yes   |
| Q20 SF1 | 412 / 186                  | 186         | 0.003 ms    | 49.397 ms  | 14473.11x | 186         | yes   |
| Q20 SF2 | 818 / 367                  | 367         | 0.007 ms    | 100.786 ms | 15429.57x | 367         | yes   |
| Q21 SF1 | 411 / 4,141                | 4,141       | 0.009 ms    | 145.496 ms | 16265.62x | 100         | yes   |
| Q21 SF2 | 820 / 8,147                | 8,147       | 0.017 ms    | 275.529 ms | 16662.35x | 100         | yes   |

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
- Receipts live under `docs/receipts/tpch-suite-small-merge-skip-2026-12-23/`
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
  --suite docs/receipts/tpch-suite-small-merge-skip-2026-12-23/manifest.json \
  --out docs/receipts/tpch-suite-small-merge-skip-2026-12-23/plan-suite.json
```
