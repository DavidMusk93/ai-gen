#!/usr/bin/env python3
"""Stream real Parquet into an aligned, exact fixed-schema Q6 SoA input."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import numpy as np
import pyarrow.parquet as pq


def export(source, output):
    table = pq.ParquetFile(source)
    rows = table.metadata.num_rows
    widths = (2, 1, 1, 4)
    offsets, end = [], 64
    for width in widths:
        end = (end + 63) & ~63
        offsets.append(end)
        end += rows * width
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("wb") as handle:
        handle.write(struct.pack("<8sIIQ4Q8x", b"AIGQ6V1\0", 1, 4, rows, *offsets))
        handle.truncate(end)
    columns = [np.memmap(output, dtype=dtype, mode="r+", offset=off, shape=(rows,))
               for dtype, off in zip(("<u2", "u1", "u1", "<u4"), offsets)] if rows else []
    names = ["l_shipdate", "l_quantity", "l_discount", "l_extendedprice"]
    base = 0
    for batch in table.iter_batches(batch_size=65536, columns=names):
        for index, (name, scale, maximum) in enumerate(zip(names, (1, 1, 100, 100),
                                                          (65535, 255, 100, 4294967295))):
            array = batch.column(batch.schema.get_field_index(name))
            if array.null_count:
                raise ValueError(f"{name}: NULL is outside this input contract")
            raw = array.to_numpy(zero_copy_only=False)
            integers = np.rint(raw * scale)
            if not np.all(np.isfinite(raw)) or np.any(integers < 0) or np.any(integers > maximum):
                raise ValueError(f"{name}: unrepresentable domain")
            if not np.array_equal(integers / scale, raw):
                raise ValueError(f"{name}: decimal reconstruction differs from original")
            columns[index][base:base + batch.num_rows] = integers
        base += batch.num_rows
    if base != rows:
        raise ValueError("Parquet row count changed during export")
    for column in columns:
        column.flush()
    return {"rows": rows, "encoded_bytes": end, "payload_bytes_per_row": 8,
            "source_sha256": sha(source), "encoded_sha256": sha(output),
            "exact_reconstruction": True, "ordering": "source Parquet, unchanged",
            "storage": ["shipdate:u16", "quantity:u8", "discount_percent:u8", "price_cents:u32"]}


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--receipt", type=Path, required=True)
    args = parser.parse_args()
    value = export(args.source, args.out)
    args.receipt.parent.mkdir(parents=True, exist_ok=True)
    args.receipt.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps(value))
