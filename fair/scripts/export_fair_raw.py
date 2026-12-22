#!/usr/bin/env python3
"""Export raw TPC-H mirror columns to headerless TSV for the fair arm.

Both engines read these exact TSV files. No query-specific flags, closures,
ranks or filtered projections are exported: every file is the verbatim raw
mirror column set with full row cardinality.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import duckdb

SCHEMAS = {
    "q21": {
        "lineitem": (
            "q21_li",
            [
                ("l_orderkey", "INTEGER"),
                ("l_suppkey", "INTEGER"),
                ("l_commitdate", "DATE"),
                ("l_receiptdate", "DATE"),
            ],
        ),
        "orders": (
            "q21_orders",
            [("o_orderkey", "INTEGER"), ("o_orderstatus", "VARCHAR")],
        ),
        "supplier": (
            "q21_supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_name", "VARCHAR"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "nation": (
            "q21_nation",
            [("n_nationkey", "INTEGER"), ("n_name", "VARCHAR")],
        ),
    },
    "q20": {
        "part": (
            "q20_part",
            [("p_partkey", "INTEGER"), ("p_name", "VARCHAR")],
        ),
        "supplier": (
            "q20_supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_name", "VARCHAR"),
                ("s_address", "VARCHAR"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "nation": (
            "q20_nation",
            [("n_nationkey", "INTEGER"), ("n_name", "VARCHAR")],
        ),
        "partsupp": (
            "q20_partsupp",
            [
                ("ps_partkey", "INTEGER"),
                ("ps_suppkey", "INTEGER"),
                ("ps_availqty", "INTEGER"),
            ],
        ),
        "lineitem": (
            "q20_li",
            [
                ("l_partkey", "INTEGER"),
                ("l_suppkey", "INTEGER"),
                ("l_shipdate", "DATE"),
                ("l_quantity", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q2": {
        "part": (
            "q2_part",
            [
                ("p_partkey", "INTEGER"),
                ("p_size", "INTEGER"),
                ("p_type", "VARCHAR"),
                ("p_mfgr", "VARCHAR"),
            ],
        ),
        "supplier": (
            "q2_supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_name", "VARCHAR"),
                ("s_address", "VARCHAR"),
                ("s_nationkey", "INTEGER"),
                ("s_phone", "VARCHAR"),
                ("s_acctbal", "DECIMAL(15,2)"),
                ("s_comment", "VARCHAR"),
            ],
        ),
        "nation": (
            "q2_nation",
            [
                ("n_nationkey", "INTEGER"),
                ("n_name", "VARCHAR"),
                ("n_regionkey", "INTEGER"),
            ],
        ),
        "region": (
            "q2_region",
            [("r_regionkey", "INTEGER"), ("r_name", "VARCHAR")],
        ),
        "partsupp": (
            "q2_partsupp",
            [
                ("ps_partkey", "INTEGER"),
                ("ps_suppkey", "INTEGER"),
                ("ps_supplycost", "DECIMAL(15,2)"),
            ],
        ),
    },
}


def sha(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def sql_string(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def export(query: str, scale: int, mirror_dir: Path, raw_dir: Path,
           manifest_path: Path) -> dict:
    raw_dir.mkdir(parents=True, exist_ok=True)
    con = duckdb.connect()
    tables = []
    for table, (mirror_prefix, columns) in SCHEMAS[query].items():
        mirror = mirror_dir / f"{mirror_prefix}_sf{scale}.parquet"
        if not mirror.exists():
            raise FileNotFoundError(f"missing raw mirror {mirror}")
        output = raw_dir / f"{table}.tsv"
        con.execute(
            f"COPY (SELECT * FROM read_parquet({sql_string(str(mirror))})) "
            f"TO {sql_string(str(output))} "
            "(FORMAT CSV, DELIMITER '\\t', HEADER false, QUOTE '', ESCAPE '')"
        )
        rows = con.execute(
            "SELECT count(*) FROM read_parquet(?)", [str(mirror)]
        ).fetchone()[0]
        tables.append({
            "table": table,
            "file": output.name,
            "rows": int(rows),
            "bytes": output.stat().st_size,
            "sha256": sha(output),
            "columns": [{"name": name, "type": kind}
                        for name, kind in columns],
            "source_mirror": mirror.name,
            "source_sha256": sha(mirror),
        })
    con.close()
    value = {
        "schema": "aigen-fair-raw-v1",
        "query": query,
        "scale": scale,
        "alignment": (
            "Both engines read the exact same headerless TSV files exported "
            "verbatim from the raw TPC-H mirror columns. No query-specific "
            "flags, closures, ranks, filters or derived columns are exported."
        ),
        "tables": tables,
    }
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(value, indent=2) + "\n")
    return value


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--query", choices=sorted(SCHEMAS), required=True)
    parser.add_argument("--scale", type=int, choices=(1, 2), required=True)
    parser.add_argument("--mirror-dir", type=Path, required=True)
    parser.add_argument("--raw-dir", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    args = parser.parse_args()
    value = export(args.query, args.scale, args.mirror_dir.resolve(),
                   args.raw_dir.resolve(), args.manifest.resolve())
    print(json.dumps({
        "query": value["query"],
        "scale": value["scale"],
        "tables": [{"table": t["table"], "rows": t["rows"],
                    "bytes": t["bytes"], "sha256": t["sha256"]}
                   for t in value["tables"]],
    }))


if __name__ == "__main__":
    main()
