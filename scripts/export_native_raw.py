#!/usr/bin/env python3
"""Export query-referenced raw TPC-H columns to headerless TSV for native duels.

Full dbgen tables are cached as Parquet under --full-raw-dir, then each query
exports its referenced columns at full table cardinality. Both engines read the
identical TSV bytes; no query filters, flags, ranks or derived keys are exported.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import duckdb

SCHEMAS = {
    "q1": {
        "lineitem": (
            "lineitem",
            [
                ("l_shipdate", "DATE"),
                ("l_returnflag", "VARCHAR"),
                ("l_linestatus", "VARCHAR"),
                ("l_quantity", "DECIMAL(15,2)"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_tax", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q3": {
        "customer": (
            "customer",
            [("c_custkey", "INTEGER"), ("c_mktsegment", "VARCHAR")],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
                ("o_shippriority", "INTEGER"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_shipdate", "DATE"),
            ],
        ),
    },
    "q4": {
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_orderdate", "DATE"),
                ("o_orderpriority", "VARCHAR"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_commitdate", "DATE"),
                ("l_receiptdate", "DATE"),
            ],
        ),
    },
    "q6": {
        "lineitem": (
            "lineitem",
            [
                ("l_shipdate", "DATE"),
                ("l_quantity", "DECIMAL(15,2)"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q10": {
        "customer": (
            "customer",
            [
                ("c_custkey", "INTEGER"),
                ("c_name", "VARCHAR"),
                ("c_address", "VARCHAR"),
                ("c_nationkey", "INTEGER"),
                ("c_phone", "VARCHAR"),
                ("c_acctbal", "DECIMAL(15,2)"),
                ("c_comment", "VARCHAR"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_returnflag", "VARCHAR"),
            ],
        ),
        "nation": (
            "nation",
            [("n_nationkey", "INTEGER"), ("n_name", "VARCHAR")],
        ),
    },
    "q11": {
        "nation": (
            "nation",
            [("n_nationkey", "INTEGER"), ("n_name", "VARCHAR")],
        ),
        "supplier": (
            "supplier",
            [("s_suppkey", "INTEGER"), ("s_nationkey", "INTEGER")],
        ),
        "partsupp": (
            "partsupp",
            [
                ("ps_partkey", "INTEGER"),
                ("ps_suppkey", "INTEGER"),
                ("ps_availqty", "INTEGER"),
                ("ps_supplycost", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q15": {
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_name", "VARCHAR"),
                ("s_address", "VARCHAR"),
                ("s_phone", "VARCHAR"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_suppkey", "INTEGER"),
                ("l_shipdate", "DATE"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q12": {
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_orderdate", "DATE"),
                ("o_orderpriority", "VARCHAR"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_shipmode", "VARCHAR"),
                ("l_shipdate", "DATE"),
                ("l_commitdate", "DATE"),
                ("l_receiptdate", "DATE"),
            ],
        ),
    },
    "q18": {
        "customer": (
            "customer",
            [("c_custkey", "INTEGER"), ("c_name", "VARCHAR")],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
                ("o_totalprice", "DECIMAL(15,2)"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_quantity", "DECIMAL(15,2)"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q19": {
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_brand", "VARCHAR"),
                ("p_size", "INTEGER"),
                ("p_container", "VARCHAR"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_partkey", "INTEGER"),
                ("l_quantity", "DECIMAL(15,2)"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_shipmode", "VARCHAR"),
                ("l_shipinstruct", "VARCHAR"),
            ],
        ),
    },
    "q5": {
        "customer": (
            "customer",
            [
                ("c_custkey", "INTEGER"),
                ("c_nationkey", "INTEGER"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_orderkey", "INTEGER"),
                ("l_suppkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
            ],
        ),
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "nation": (
            "nation",
            [
                ("n_nationkey", "INTEGER"),
                ("n_name", "VARCHAR"),
                ("n_regionkey", "INTEGER"),
            ],
        ),
        "region": (
            "region",
            [
                ("r_regionkey", "INTEGER"),
                ("r_name", "VARCHAR"),
            ],
        ),
    },
    "q7": {
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_suppkey", "INTEGER"),
                ("l_orderkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_shipdate", "DATE"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
            ],
        ),
        "customer": (
            "customer",
            [
                ("c_custkey", "INTEGER"),
                ("c_nationkey", "INTEGER"),
            ],
        ),
        "nation": (
            "nation",
            [
                ("n_nationkey", "INTEGER"),
                ("n_name", "VARCHAR"),
            ],
        ),
    },
    "q8": {
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_type", "VARCHAR"),
            ],
        ),
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_partkey", "INTEGER"),
                ("l_suppkey", "INTEGER"),
                ("l_orderkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
            ],
        ),
        "customer": (
            "customer",
            [
                ("c_custkey", "INTEGER"),
                ("c_nationkey", "INTEGER"),
            ],
        ),
        "nation": (
            "nation",
            [
                ("n_nationkey", "INTEGER"),
                ("n_name", "VARCHAR"),
                ("n_regionkey", "INTEGER"),
            ],
        ),
        "region": (
            "region",
            [
                ("r_regionkey", "INTEGER"),
                ("r_name", "VARCHAR"),
            ],
        ),
    },
    "q9": {
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_name", "VARCHAR"),
            ],
        ),
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_nationkey", "INTEGER"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_partkey", "INTEGER"),
                ("l_suppkey", "INTEGER"),
                ("l_orderkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_quantity", "DECIMAL(15,2)"),
            ],
        ),
        "partsupp": (
            "partsupp",
            [
                ("ps_partkey", "INTEGER"),
                ("ps_suppkey", "INTEGER"),
                ("ps_supplycost", "DECIMAL(15,2)"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_orderdate", "DATE"),
            ],
        ),
        "nation": (
            "nation",
            [
                ("n_nationkey", "INTEGER"),
                ("n_name", "VARCHAR"),
            ],
        ),
    },
    "q13": {
        "customer": (
            "customer",
            [("c_custkey", "INTEGER")],
        ),
        "orders": (
            "orders",
            [
                ("o_orderkey", "INTEGER"),
                ("o_custkey", "INTEGER"),
                ("o_comment", "VARCHAR"),
            ],
        ),
    },
    "q14": {
        "lineitem": (
            "lineitem",
            [
                ("l_partkey", "INTEGER"),
                ("l_extendedprice", "DECIMAL(15,2)"),
                ("l_discount", "DECIMAL(15,2)"),
                ("l_shipdate", "DATE"),
            ],
        ),
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_type", "VARCHAR"),
            ],
        ),
    },
    "q16": {
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_brand", "VARCHAR"),
                ("p_type", "VARCHAR"),
                ("p_size", "INTEGER"),
            ],
        ),
        "supplier": (
            "supplier",
            [
                ("s_suppkey", "INTEGER"),
                ("s_comment", "VARCHAR"),
            ],
        ),
        "partsupp": (
            "partsupp",
            [
                ("ps_partkey", "INTEGER"),
                ("ps_suppkey", "INTEGER"),
            ],
        ),
    },
    "q17": {
        "part": (
            "part",
            [
                ("p_partkey", "INTEGER"),
                ("p_brand", "VARCHAR"),
                ("p_container", "VARCHAR"),
            ],
        ),
        "lineitem": (
            "lineitem",
            [
                ("l_partkey", "INTEGER"),
                ("l_quantity", "DECIMAL(15,2)"),
                ("l_extendedprice", "DECIMAL(15,2)"),
            ],
        ),
    },
    "q22": {
        "customer": (
            "customer",
            [
                ("c_custkey", "INTEGER"),
                ("c_phone", "VARCHAR"),
                ("c_acctbal", "DECIMAL(15,2)"),
            ],
        ),
        "orders": (
            "orders",
            [
                ("o_custkey", "INTEGER"),
                ("o_orderdate", "DATE"),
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


def ensure_full_raw(full_raw_dir: Path, scale: int, table_names: set[str]) -> None:
    missing = [table for table in sorted(table_names)
               if not (full_raw_dir / f"{table}_sf{scale}.parquet").is_file()]
    if not missing:
        return
    full_raw_dir.mkdir(parents=True, exist_ok=True)
    con = duckdb.connect()
    con.execute("INSTALL tpch")
    con.execute("LOAD tpch")
    con.execute(f"CALL dbgen(sf={scale})")
    for table in missing:
        target = full_raw_dir / f"{table}_sf{scale}.parquet"
        temp = full_raw_dir / f".{table}_sf{scale}.parquet.tmp"
        con.execute(f"COPY (SELECT * FROM {table}) TO {sql_string(str(temp))} "
                    "(FORMAT PARQUET, COMPRESSION ZSTD)")
        temp.replace(target)
    con.close()


def export(query: str, scale: int, full_raw_dir: Path, raw_dir: Path,
           manifest_path: Path) -> dict:
    schema = SCHEMAS[query]
    all_tables = {
        entry[0] for query_schema in SCHEMAS.values()
        for entry in query_schema.values()
    }
    ensure_full_raw(full_raw_dir, scale, all_tables)
    raw_dir.mkdir(parents=True, exist_ok=True)
    con = duckdb.connect()
    tables = []
    for table, (mirror_table, columns) in schema.items():
        source = full_raw_dir / f"{mirror_table}_sf{scale}.parquet"
        output = raw_dir / f"{table}.tsv"
        column_sql = ", ".join(name for name, _ in columns)
        con.execute(
            f"COPY (SELECT {column_sql} FROM read_parquet({sql_string(str(source))})) "
            f"TO {sql_string(str(output))} "
            "(FORMAT CSV, DELIMITER '\\t', HEADER false, QUOTE '', ESCAPE '')"
        )
        rows = con.execute(
            "SELECT count(*) FROM read_parquet(?)", [str(source)]
        ).fetchone()[0]
        tables.append({
            "table": table,
            "file": output.name,
            "rows": int(rows),
            "bytes": output.stat().st_size,
            "sha256": sha(output),
            "columns": [{"name": name, "type": kind} for name, kind in columns],
            "source_mirror": source.name,
            "source_sha256": sha(source),
        })
    con.close()
    value = {
        "schema": "aigen-native-raw-v1",
        "query": query,
        "scale": scale,
        "alignment": (
            "Both engines read the exact same headerless TSV files exported "
            "from full-cardinality dbgen raw tables (query-referenced columns "
            "only). No filters, flags, ranks or derived keys are exported."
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
    parser.add_argument("--full-raw-dir", type=Path, required=True)
    parser.add_argument("--raw-dir", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    args = parser.parse_args()
    value = export(args.query, args.scale, args.full_raw_dir.resolve(),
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
