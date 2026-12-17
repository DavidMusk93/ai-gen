#!/usr/bin/env python3
"""Stream exact Q1/Q6 columns into the bounded AIGFLOW1 aligned SoA schema."""
import argparse
import json
import struct
from pathlib import Path

import numpy as np
import pyarrow.parquet as pq

from export_q6 import sha

NAMES = ("l_shipdate", "l_quantity", "l_discount", "l_extendedprice",
         "l_tax", "l_returnflag", "l_linestatus")
WIDTHS = (2, 1, 1, 4, 1, 1, 1)
DTYPES = ("<u2", "u1", "u1", "<u4", "u1", "u1", "u1")


def export(source, output):
    table = pq.ParquetFile(source)
    rows, end, offsets = table.metadata.num_rows, 128, []
    for width in WIDTHS:
        end = (end + 63) & ~63
        offsets.append(end)
        end += rows * width
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("wb") as handle:
        handle.write(struct.pack("<8sIIQ8Q40x", b"AIGFLOW1", 1, 7, rows, *offsets, 0))
        handle.truncate(end)
    columns = [np.memmap(output, dtype=dtype, mode="r+", offset=offset, shape=(rows,))
               for dtype, offset in zip(DTYPES, offsets)] if rows else []
    base = 0
    for batch in table.iter_batches(batch_size=65536, columns=NAMES):
        for c, name in enumerate(NAMES):
            array = batch.column(batch.schema.get_field_index(name))
            if array.null_count:
                raise ValueError(f"{name}: NULL outside encoded schema")
            raw = array.to_numpy(zero_copy_only=False)
            if c < 5:
                scale = (1, 1, 100, 100, 100)[c]
                maximum = (65535, 255, 100, 4294967295, 100)[c]
                values = np.rint(raw * scale)
                if not np.all(np.isfinite(raw)) or np.any(values < 0) or np.any(values > maximum):
                    raise ValueError(f"{name}: value outside unsigned domain")
                if not np.array_equal(values / scale, raw):
                    raise ValueError(f"{name}: decimal reconstruction is lossy")
            else:
                domain = ("A", "N", "R") if c == 5 else ("F", "O")
                values = np.full(len(raw), 255, dtype=np.uint8)
                for index, flag in enumerate(domain):
                    values[raw == flag] = index
                if np.any(values == 255):
                    raise ValueError(f"{name}: unknown fixed-domain flag")
            columns[c][base:base + batch.num_rows] = values
        base += batch.num_rows
    if base != rows:
        raise ValueError("Parquet row count changed during export")
    for column in columns:
        column.flush()
    return {"schema": "AIGFLOW1", "rows": rows, "encoded_bytes": end,
            "payload_bytes_per_row": 11, "source_sha256": sha(source), "encoded_sha256": sha(output),
            "exact_reconstruction": True, "ordering": "source Parquet, unchanged",
            "storage": ["shipdate:u16", "quantity:u8", "discount_percent:u8", "price_cents:u32",
                        "tax_percent:u8", "returnflag_index:u8", "linestatus_index:u8"],
            "domains": {"returnflag": ["A", "N", "R"], "linestatus": ["F", "O"]}}


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--receipt", type=Path, required=True)
    args = parser.parse_args()
    result = export(args.source, args.out)
    args.receipt.parent.mkdir(parents=True, exist_ok=True)
    args.receipt.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result))
