# Parquet read and write vertical slices

The Parquet vertical slices measure a plan-driven Q6 scan and a compact-column
writer against DuckDB 2.0.1. They are evidence for the engine line, not a
claim about arbitrary SQL text or schemas.

## Read slice

| Scenario | fused feature scan | eager compact | DuckDB read_parquet | fused / DuckDB | eager / fused |
| -------- | -----------------: | ------------: | ------------------: | -------------: | ------------: |
| Q6 SF1   | 28.377 ms          | 127.051 ms    | 121.230 ms          | 0.234073       | 4.4773        |
| Q6 SF2   | 56.435 ms          | 253.646 ms    | 220.130 ms          | 0.256373       | 4.4945        |

- Feature probe selects dictionary-mask JIT decoding or eager compact+flow.
- Admitted pages use fast Snappy, compiled op plans, mapped RLE decoders and a
  feature-only JIT scan.
- Planner keeps full price materialization and the checked decoder as oracle and
  fallback.
- Read receipts: `docs/receipts/parquet-native-scanfilter-2026-12-24/compare-parquet-q6-sf*.json`.

## Write slice

| Scenario | writer JIT | bytes      | DuckDB COPY | bytes      | time ratio | bytes ratio |
| -------- | ---------: | ---------: | ----------: | ---------: | ---------: | ----------: |
| SF1      | 125.549 ms | 53.301 MB  | 443.435 ms  | 51.860 MB  | 0.283129   | 1.027783    |
| SF2      | 260.243 ms | 106.565 MB | 897.481 ms  | 103.683 MB | 0.289970   | 1.027797    |

- Writer selects dictionary/plain layouts and per-column codecs under a 5% byte
  budget.
- Auto-plan carries `adaptive_mixed_turbo`; plain, raw and max profiles stay
  rejected by budget.
- Timed writer includes dictionary build, encoding, Snappy compression and page
  writes.
- Write receipts: `docs/receipts/parquet-native-scanfilter-2026-12-24/compare-parquet-write-sf*.json`.

## Writer scratch reuse A/B

| Scenario | baseline   | reuse      | speedup | output bytes          | output hash |
| -------- | ---------: | ---------: | ------: | --------------------: | ----------: |
| SF1      | 131.903 ms | 126.170 ms | 1.0454x | 53301130 / 53301130   | identical   |
| SF2      | 270.936 ms | 259.176 ms | 1.0454x | 106565198 / 106565198 | identical   |

- Baseline and candidate binaries were built with the same gcc `-O3` flags and
  measured in alternating paired visits.
- Reused buffers cover dictionary staging, raw page bodies, Snappy output and the
  128 KiB hash table.
- Page writes are unbuffered and bit-identical to the baseline output.
- Historical A/B receipts: `docs/receipts/parquet-writer-reuse-2026-12-22/ab-writer-sf*.json`.

## Rejected probes and history

- Selective price materialization, shorter plan copies and four-way plan unrolling
  lost to the sequential 16-byte runner.
- Snappy word-match, 32-bit window table, skip sweeps, typed narrow dictionary
  indices and table-clear variants lost.
- Historical details and negative numbers remain in `feedback/0103`-`0109` and
  `feedback/0136`.
