# Vortex-inspired lightweight columnar source slice

This slice applies Vortex source design: logical blocks with zone statistics,
frame-of-reference bit-packed segments, aligned segments and mmap zero-copy.
Predicate evaluation runs on encoded values with late price decoding.

It is a format experiment separate from the same-input raw TSV full-chain
protocol, which remains the fairness baseline.

## Layout

| Component                                                               | Role                                                                                                |
| ----------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| `include/aigen_vortex_source.h`, `src/aigen_vortex_source.c`            | Reader/writer, footer validation, 8K block metadata, FoR+bitpack segments, zone pruning and Q6 scan |
| `src/aigen_vortex_source_bench.c`                                       | Encode/scan benchmark CLI driven by the paired comparator                                           |
| `tests/test_vortex_source.c`                                            | Roundtrip, exact Q6 sum, zone pruning and zero-width constant-column tests                          |
| `scripts/compare_vortex_source.py`                                      | Alternating paired comparison against DuckDB `read_parquet` on the same four-column data            |
| `docs/receipts/vortex-source-2026-12-25/compare-vortex-source-sf2.json` | SF2 receipt with exactness, bytes and source identity                                               |

## File format

The file starts with an 8-byte `AIGV0001` magic and a 40-byte header holding
row count, logical block size, block count and footer location.

Each logical block defaults to 8,192 rows and stores four frame-of-reference
bit-packed segments (`l_shipdate`, `l_quantity`, `l_discount`,
`l_extendedprice`).

Every segment has an 8-byte padding tail so bit extraction can load one
64-bit word without boundary branches.

The footer stores one 104-byte entry per block with row count and, per column,
`min`, `max`, bit width, payload length and offset.

Open validates magic, bounds, width, payload-length formula, block row sums and
exact file coverage before admitting the mapped file.

Blocks whose `min`/`max` cannot satisfy the Q6 predicate are skipped.
Predicate evaluation runs directly on bit-packed shipdate/quantity/discount
values, and price bits are decoded only for rows that pass.

## SF2 result

Q6 vertical slice on `li_sf2.flow` and the four-column DuckDB SNAPPY Parquet copy (
11,997,996 rows):

| Metric             | ai-gen lightweight source | DuckDB Parquet | Ratio    |
| ------------------ | ------------------------: | -------------: | -------: |
| Scan (open + scan) | 70.887 ms                 | 207.163 ms     | 0.342179 |
| File bytes         | 69,187,757                | 103,686,782    | 0.667277 |
| Encode             | 190.408 ms                | n/a            | n/a      |

Zone maps did not prune blocks on unsorted lineitem data (`blocks_pruned=0`).
The gain comes from narrower bit-packed payloads and late selected-row price
decoding.

The paired receipt stays exact on sum and count and records `eligible: true`
with relMAD <= 0.10.

## Commands

```bash
make build/aigen_vortex_source_bench build/test_vortex_source
./build/test_vortex_source
python3 scripts/compare_vortex_source.py \
  --input .tmp/li_sf2.flow --parquet .tmp/li_sf2.parquet \
  --binary build/aigen_vortex_source_bench --rounds 11 \
  --out docs/receipts/vortex-source-2026-12-25/compare-vortex-source-sf2.json
```
