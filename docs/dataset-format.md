# Dataset format

The kernel reads columns in place, so the file format *is* the kernel's input
contract. It is deliberately boring: a fixed header, fixed-size descriptors, then
64-byte aligned column payloads. Nothing in the timed region parses it.

## Layout

```text
offset 0     header (48 bytes)
             char     magic[8]        "AIGENv1\0"
             uint32   version        1
             uint32   column_count   1..16
             uint64   rows
             uint64   descriptor_offset  (48)
             uint64   payload_offset     (64-byte aligned)
             uint64   reserved       0

offset 48    descriptor[column_count] (56 bytes each)
             char     name[24]       NUL padded
             uint32   type           1 = f64, 2 = i32, 3 = i8
             uint32   element_size   8, 4 or 1
             uint64   offset         from the start of the file
             uint64   bytes          element_size * rows
             uint64   reserved       0

offset payload_offset
             64-byte aligned payloads, in descriptor order
```

All integers are little-endian. The loader checks every descriptor against the
mapping size and the row count before handing out a pointer; a truncated or
inconsistent file is refused, not partially read.

## Why this shape

| Decision                         | Reason                                                                                               |
| -------------------------------- | ---------------------------------------------------------------------------------------------------- |
| descriptors before payloads      | one pass to validate, zero copies to read                                                            |
| element size repeated per column | a mismatch between type and size is caught instead of trusted                                        |
| 64-byte payload alignment        | a vector load can start on a cache line; the generator can declare alignment without a runtime check |
| no compression                   | the first milestone measures the *kernel*; compression is a separate, measurable plan decision       |

## Columns used by the Q1 plan

| Column            | Type | Source expression                       |
| ----------------- | ---- | --------------------------------------- |
| `l_shipdate`      | i32  | `l_shipdate - DATE '1970-01-01'` (days) |
| `l_quantity`      | f64  | `CAST(l_quantity AS DOUBLE)`            |
| `l_extendedprice` | f64  | `CAST(l_extendedprice AS DOUBLE)`       |
| `l_discount`      | f64  | `CAST(l_discount AS DOUBLE)`            |
| `l_tax`           | f64  | `CAST(l_tax AS DOUBLE)`                 |
| `l_returnflag`    | i8   | first byte of the VARCHAR               |
| `l_linestatus`    | i8   | first byte of the VARCHAR               |

`scripts/export_tpch.py` writes this file and a Parquet export of the same table
from one DuckDB query, so the kernel and the baseline see identical values in
identical order.

## Full Q3 tables

The full three-table Q3 comparison additionally uses `--full-orders-out`
(and `--full-orders-parquet`) for
`orders(o_orderkey, o_custkey, o_orderdate, o_shippriority)`, with the same

key order, and `--customer-out` (and `--customer-parquet`) for
`customer(c_custkey, c_mktsegment)`.

`c_mktsegment` uses the same first-byte i8 convention as lineitem VARCHAR
columns; the dense semi-join membership set covers the qualifying
`c_custkey` range.
