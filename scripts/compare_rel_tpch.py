#!/usr/bin/env python3
"""Paired full-chain comparison for the native relational TPC-H engine.

Both engines read the same raw headerless TSV files, execute standard SQL
semantics, and write a TSV result. The ai-gen window includes plan finalization,
JIT preparation, raw source parsing, the relational pipeline and the sink.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import statistics
import subprocess
import sys
import time
from decimal import Decimal, InvalidOperation
from pathlib import Path

import duckdb

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from q6_protocol import cpus_for, quiet as core_quiet
from source_identity import repository_identity, sha_file

Q2_SQL = """
SELECT s_acctbal, s_name, n_name, p_partkey, p_mfgr,
       s_address, s_phone, s_comment
FROM part, supplier, partsupp, nation, region
WHERE p_partkey = ps_partkey
  AND s_suppkey = ps_suppkey
  AND p_size = 15
  AND p_type LIKE '%BRASS'
  AND s_nationkey = n_nationkey
  AND n_regionkey = r_regionkey
  AND r_name = 'EUROPE'
  AND ps_supplycost = (
    SELECT min(ps_supplycost)
    FROM partsupp, supplier, nation, region
    WHERE p_partkey = ps_partkey
      AND s_suppkey = ps_suppkey
      AND s_nationkey = n_nationkey
      AND n_regionkey = r_regionkey
      AND r_name = 'EUROPE'
  )
ORDER BY s_acctbal DESC, n_name, s_name, p_partkey
LIMIT 100
"""

Q20_SQL = """
SELECT s_name, s_address
FROM supplier, nation
WHERE s_suppkey IN (
    SELECT ps_suppkey
    FROM partsupp
    WHERE ps_partkey IN (
        SELECT p_partkey
        FROM part
        WHERE p_name LIKE 'forest%'
    )
    AND ps_availqty > (
        SELECT 0.5 * sum(l_quantity)
        FROM lineitem
        WHERE l_partkey = ps_partkey
          AND l_suppkey = ps_suppkey
          AND l_shipdate >= date '1994-01-01'
          AND l_shipdate < date '1995-01-01'
    )
)
AND s_nationkey = n_nationkey
AND n_name = 'CANADA'
ORDER BY s_name
"""

Q21_SQL = """
SELECT s_name, count(*) AS numwait
FROM supplier, lineitem l1, orders, nation
WHERE s_suppkey = l1.l_suppkey
  AND o_orderkey = l1.l_orderkey
  AND o_orderstatus = 'F'
  AND l1.l_receiptdate > l1.l_commitdate
  AND EXISTS (
    SELECT * FROM lineitem l2
    WHERE l2.l_orderkey = l1.l_orderkey
      AND l2.l_suppkey <> l1.l_suppkey
  )
  AND NOT EXISTS (
    SELECT * FROM lineitem l3
    WHERE l3.l_orderkey = l1.l_orderkey
      AND l3.l_suppkey <> l1.l_suppkey
      AND l3.l_receiptdate > l3.l_commitdate
  )
  AND s_nationkey = n_nationkey
  AND n_name = 'SAUDI ARABIA'
GROUP BY s_name
ORDER BY numwait DESC, s_name
LIMIT 100
"""

Q1_SQL = """
SELECT l_returnflag, l_linestatus,
       sum(l_quantity) AS sum_qty,
       sum(l_extendedprice) AS sum_base_price,
       sum(l_extendedprice * (1 - l_discount)) AS sum_disc_price,
       sum(l_extendedprice * (1 - l_discount) * (1 + l_tax)) AS sum_charge,
       avg(l_quantity) AS avg_qty,
       avg(l_extendedprice) AS avg_price,
       avg(l_discount) AS avg_disc,
       count(*) AS count_order
FROM lineitem
WHERE l_shipdate <= DATE '1998-12-01'
GROUP BY l_returnflag, l_linestatus
ORDER BY l_returnflag, l_linestatus
"""

Q3_SQL = """
SELECT l_orderkey,
       sum(l_extendedprice * (1 - l_discount)) AS revenue,
       o_orderdate, o_shippriority
FROM customer, orders, lineitem
WHERE c_mktsegment = 'BUILDING'
  AND c_custkey = o_custkey
  AND l_orderkey = o_orderkey
  AND o_orderdate < DATE '1995-03-15'
  AND l_shipdate > DATE '1995-03-15'
GROUP BY l_orderkey, o_orderdate, o_shippriority
ORDER BY revenue DESC, o_orderdate
LIMIT 10
"""

Q4_SQL = """
SELECT o_orderpriority, count(*) AS order_count
FROM orders
WHERE o_orderdate >= DATE '1993-07-01'
  AND o_orderdate < DATE '1993-10-01'
  AND EXISTS (
    SELECT * FROM lineitem
    WHERE l_orderkey = o_orderkey
      AND l_commitdate < l_receiptdate
  )
GROUP BY o_orderpriority
ORDER BY o_orderpriority
"""

Q6_SQL = """
SELECT sum(l_extendedprice * l_discount) AS revenue
FROM lineitem
WHERE l_shipdate >= DATE '1994-01-01'
  AND l_shipdate < DATE '1995-01-01'
  AND l_discount BETWEEN 0.05 AND 0.07
  AND l_quantity < 24
"""

Q12_SQL = """
SELECT l_shipmode,
       sum(CASE WHEN o_orderpriority IN ('1-URGENT', '2-HIGH')
                THEN 1 ELSE 0 END) AS high_line_count,
       sum(CASE WHEN o_orderpriority NOT IN ('1-URGENT', '2-HIGH')
                THEN 1 ELSE 0 END) AS low_line_count
FROM orders, lineitem
WHERE o_orderkey = l_orderkey
  AND l_shipmode IN ('MAIL', 'SHIP')
  AND l_commitdate < l_receiptdate
  AND l_shipdate < l_commitdate
  AND l_receiptdate >= DATE '1994-01-01'
  AND o_orderdate < DATE '1995-01-01'
GROUP BY l_shipmode
ORDER BY l_shipmode
"""

Q18_SQL = """
SELECT c_name, c_custkey, o_orderkey, o_orderdate, o_totalprice,
       sum(l_quantity)
FROM customer, orders, lineitem
WHERE o_orderkey IN (
    SELECT l_orderkey
    FROM lineitem
    GROUP BY l_orderkey
    HAVING sum(l_quantity) > 300
  )
  AND c_custkey = o_custkey
  AND o_orderkey = l_orderkey
GROUP BY c_name, c_custkey, o_orderkey, o_orderdate, o_totalprice
ORDER BY o_totalprice DESC, o_orderdate
LIMIT 100
"""

Q19_SQL = """
SELECT sum(l_extendedprice * (1 - l_discount)) AS revenue
FROM lineitem, part
WHERE (
    p_partkey = l_partkey
    AND p_brand = 'Brand#12'
    AND p_container IN ('SM CASE', 'SM BOX', 'SM PACK', 'SM PKG')
    AND l_quantity >= 1 AND l_quantity <= 11
    AND p_size BETWEEN 1 AND 5
    AND l_shipmode IN ('AIR', 'AIR REG')
    AND l_shipinstruct = 'DELIVER IN PERSON'
  ) OR (
    p_partkey = l_partkey
    AND p_brand = 'Brand#23'
    AND p_container IN ('MED BAG', 'MED BOX', 'MED PKG', 'MED PACK')
    AND l_quantity >= 10 AND l_quantity <= 20
    AND p_size BETWEEN 1 AND 10
    AND l_shipmode IN ('AIR', 'AIR REG')
    AND l_shipinstruct = 'DELIVER IN PERSON'
  ) OR (
    p_partkey = l_partkey
    AND p_brand = 'Brand#34'
    AND p_container IN ('LG CASE', 'LG BOX', 'LG PACK', 'LG PKG')
    AND l_quantity >= 20 AND l_quantity <= 30
    AND p_size BETWEEN 1 AND 15
    AND l_shipmode IN ('AIR', 'AIR REG')
    AND l_shipinstruct = 'DELIVER IN PERSON'
  )
"""

Q5_SQL = """
SELECT n_name, sum(l_extendedprice * (1 - l_discount)) AS revenue
FROM customer, orders, lineitem, supplier, nation, region
WHERE c_custkey = o_custkey
  AND l_orderkey = o_orderkey
  AND l_suppkey = s_suppkey
  AND c_nationkey = s_nationkey
  AND s_nationkey = n_nationkey
  AND n_regionkey = r_regionkey
  AND r_name = 'ASIA'
  AND o_orderdate >= DATE '1994-01-01'
  AND o_orderdate < DATE '1995-01-01'
GROUP BY n_name
ORDER BY revenue DESC
"""

Q7_SQL = """
SELECT n1.n_name AS supp_nation, n2.n_name AS cust_nation,
       extract(year FROM l_shipdate) AS l_year,
       sum(l_extendedprice * (1 - l_discount)) AS revenue
FROM supplier, lineitem, orders, customer, nation n1, nation n2
WHERE s_suppkey = l_suppkey
  AND o_orderkey = l_orderkey
  AND c_custkey = o_custkey
  AND s_nationkey = n1.n_nationkey
  AND c_nationkey = n2.n_nationkey
  AND ((n1.n_name = 'FRANCE' AND n2.n_name = 'GERMANY')
    OR (n1.n_name = 'GERMANY' AND n2.n_name = 'FRANCE'))
  AND l_shipdate BETWEEN DATE '1995-01-01' AND DATE '1996-12-31'
GROUP BY supp_nation, cust_nation, l_year
ORDER BY supp_nation, cust_nation, l_year
"""

Q8_SQL = """
SELECT o_year,
       sum(CASE WHEN nation = 'BRAZIL' THEN volume ELSE 0 END) / sum(volume) AS mkt_share
FROM (
  SELECT extract(year FROM o_orderdate) AS o_year,
         l_extendedprice * (1 - l_discount) AS volume,
         n2.n_name AS nation
  FROM part, supplier, lineitem, orders, customer, nation n1, nation n2, region
  WHERE p_partkey = l_partkey
    AND s_suppkey = l_suppkey
    AND l_orderkey = o_orderkey
    AND o_custkey = c_custkey
    AND c_nationkey = n1.n_nationkey
    AND n1.n_regionkey = r_regionkey
    AND r_name = 'AMERICA'
    AND s_nationkey = n2.n_nationkey
    AND o_orderdate BETWEEN DATE '1995-01-01' AND DATE '1996-12-31'
    AND p_type = 'ECONOMY ANODIZED STEEL'
) AS all_nations
GROUP BY o_year
ORDER BY o_year
"""

Q9_SQL = """
SELECT nation, o_year, sum(amount) AS sum_profit
FROM (
  SELECT n_name AS nation, extract(year FROM o_orderdate) AS o_year,
         l_extendedprice * (1 - l_discount) - ps_supplycost * l_quantity AS amount
  FROM part, supplier, lineitem, partsupp, orders, nation
  WHERE s_suppkey = l_suppkey
    AND ps_suppkey = s_suppkey
    AND ps_partkey = l_partkey
    AND p_partkey = l_partkey
    AND o_orderkey = l_orderkey
    AND s_nationkey = n_nationkey
    AND p_name LIKE '%green%'
) AS profit
GROUP BY nation, o_year
ORDER BY nation, o_year DESC
"""

Q13_SQL = """
SELECT c_count, count(*) AS custdist
FROM (
  SELECT c_custkey, count(o_orderkey) AS c_count
  FROM customer LEFT OUTER JOIN orders
    ON c_custkey = o_custkey
   AND o_comment NOT LIKE '%special%requests%'
  GROUP BY c_custkey
) AS c_orders
GROUP BY c_count
ORDER BY custdist DESC, c_count DESC
"""

Q14_SQL = """
SELECT 100.00 * sum(CASE WHEN p_type LIKE 'PROMO%'
                         THEN l_extendedprice * (1 - l_discount) ELSE 0 END)
       / sum(l_extendedprice * (1 - l_discount)) AS promo_revenue
FROM lineitem, part
WHERE l_partkey = p_partkey
  AND l_shipdate >= DATE '1995-09-01'
  AND l_shipdate < DATE '1995-10-01'
"""

Q16_SQL = """
SELECT p_brand, p_type, p_size, count(DISTINCT ps_suppkey) AS supplier_cnt
FROM partsupp, part
WHERE p_partkey = ps_partkey
  AND p_brand <> 'Brand#45'
  AND p_type NOT LIKE 'MEDIUM POLISHED%'
  AND p_size IN (49, 14, 23, 45, 19, 3, 36, 9)
  AND ps_suppkey NOT IN (
    SELECT s_suppkey FROM supplier WHERE s_comment LIKE '%Customer%Complaints%')
GROUP BY p_brand, p_type, p_size
ORDER BY supplier_cnt DESC, p_brand, p_type, p_size
"""

Q17_SQL = """
SELECT sum(l_extendedprice) / 7.0 AS avg_yearly
FROM part, lineitem
WHERE p_partkey = l_partkey
  AND p_brand = 'Brand#23'
  AND p_container = 'MED BOX'
  AND l_quantity < 0.2 * (
    SELECT avg(l_quantity) FROM lineitem l2 WHERE l2.l_partkey = p_partkey)
"""

Q22_SQL = """
SELECT cntrycode, count(*) AS numcust, sum(c_acctbal) AS totacctbal
FROM (
  SELECT substring(c_phone FROM 1 FOR 2) AS cntrycode, c_acctbal
  FROM customer
  WHERE substring(c_phone FROM 1 FOR 2) IN ('13', '31', '23', '29', '30', '18', '17')
    AND c_acctbal > (
      SELECT avg(c_acctbal) FROM customer
      WHERE c_acctbal > 0.00
        AND substring(c_phone FROM 1 FOR 2) IN ('13', '31', '23', '29', '30', '18', '17'))
    AND NOT EXISTS (
      SELECT * FROM orders
      WHERE o_custkey = c_custkey
        AND o_orderdate >= DATE '1993-10-01'
        AND o_orderdate < DATE '1994-01-01')
) AS custsale
GROUP BY cntrycode
ORDER BY cntrycode
"""

Q10_SQL = """
SELECT c_custkey, c_name,
       sum(l_extendedprice * (1 - l_discount)) AS revenue,
       c_acctbal, n_name, c_address, c_phone, c_comment
FROM customer, orders, lineitem, nation
WHERE c_custkey = o_custkey
  AND l_orderkey = o_orderkey
  AND o_orderdate >= DATE '1993-10-01'
  AND o_orderdate < DATE '1994-01-01'
  AND l_returnflag = 'R'
  AND c_nationkey = n_nationkey
GROUP BY c_custkey, c_name, c_acctbal, c_phone, n_name, c_address, c_comment
ORDER BY revenue DESC
LIMIT 20
"""

Q11_SQL = """
SELECT ps_partkey, sum(ps_supplycost * ps_availqty) AS value
FROM partsupp, supplier, nation
WHERE ps_suppkey = s_suppkey
  AND s_nationkey = n_nationkey
  AND n_name = 'GERMANY'
GROUP BY ps_partkey
HAVING sum(ps_supplycost * ps_availqty) > (
  SELECT sum(ps_supplycost * ps_availqty) * 0.0001
  FROM partsupp, supplier, nation
  WHERE ps_suppkey = s_suppkey
    AND s_nationkey = n_nationkey
    AND n_name = 'GERMANY'
)
ORDER BY value DESC
"""

Q15_SQL = """
SELECT s_suppkey, s_name, s_address, s_phone, total_revenue
FROM supplier, (
  SELECT l_suppkey AS supplier_no,
         sum(l_extendedprice * (1 - l_discount)) AS total_revenue
  FROM lineitem
  WHERE l_shipdate >= DATE '1996-01-01'
    AND l_shipdate < DATE '1996-04-01'
  GROUP BY l_suppkey
) revenue
WHERE s_suppkey = supplier_no
  AND total_revenue = (
    SELECT max(total_revenue)
    FROM (
      SELECT l_suppkey AS supplier_no,
             sum(l_extendedprice * (1 - l_discount)) AS total_revenue
      FROM lineitem
      WHERE l_shipdate >= DATE '1996-01-01'
        AND l_shipdate < DATE '1996-04-01'
      GROUP BY l_suppkey
    ) top_revenue
  )
ORDER BY s_suppkey
"""

QUERIES = {
    "q1": {
        "sql": Q1_SQL,
        "tables": ("lineitem",),
    },
    "q3": {
        "sql": Q3_SQL,
        "tables": ("customer", "orders", "lineitem"),
    },
    "q4": {
        "sql": Q4_SQL,
        "tables": ("orders", "lineitem"),
    },
    "q6": {
        "sql": Q6_SQL,
        "tables": ("lineitem",),
    },
    "q10": {
        "sql": Q10_SQL,
        "tables": ("customer", "orders", "lineitem", "nation"),
    },
    "q11": {
        "sql": Q11_SQL,
        "tables": ("nation", "supplier", "partsupp"),
    },
    "q12": {
        "sql": Q12_SQL,
        "tables": ("orders", "lineitem"),
    },
    "q15": {
        "sql": Q15_SQL,
        "tables": ("supplier", "lineitem"),
    },
    "q18": {
        "sql": Q18_SQL,
        "tables": ("customer", "orders", "lineitem"),
    },
    "q19": {
        "sql": Q19_SQL,
        "tables": ("part", "lineitem"),
    },
    "q21": {
        "sql": Q21_SQL,
        "tables": ("lineitem", "orders", "supplier", "nation"),
    },
    "q20": {
        "sql": Q20_SQL,
        "tables": ("part", "supplier", "nation", "partsupp", "lineitem"),
    },
    "q2": {
        "sql": Q2_SQL,
        "tables": ("part", "supplier", "nation", "region", "partsupp"),
    },
    "q5": {
        "sql": Q5_SQL,
        "tables": ("customer", "orders", "lineitem", "supplier", "nation", "region"),
    },
    "q7": {
        "sql": Q7_SQL,
        "tables": ("supplier", "lineitem", "orders", "customer", "nation"),
    },
    "q8": {
        "sql": Q8_SQL,
        "tables": ("part", "supplier", "lineitem", "orders", "customer",
                   "nation", "region"),
    },
    "q9": {
        "sql": Q9_SQL,
        "tables": ("part", "supplier", "lineitem", "partsupp", "orders", "nation"),
    },
    "q13": {
        "sql": Q13_SQL,
        "tables": ("customer", "orders"),
    },
    "q14": {
        "sql": Q14_SQL,
        "tables": ("lineitem", "part"),
    },
    "q16": {
        "sql": Q16_SQL,
        "tables": ("partsupp", "part", "supplier"),
    },
    "q17": {
        "sql": Q17_SQL,
        "tables": ("part", "lineitem"),
    },
    "q22": {
        "sql": Q22_SQL,
        "tables": ("customer", "orders"),
    },
}


def sql_string(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def raw_manifest(raw_dir: Path) -> dict:
    path = raw_dir / "manifest.json"
    value = json.loads(path.read_text())
    for table in value["tables"]:
        raw = raw_dir / table["file"]
        if not raw.exists():
            raise RuntimeError(f"missing raw input {raw}")
        if raw.stat().st_size != table["bytes"] or sha_file(raw) != table["sha256"]:
            raise RuntimeError(f"raw input changed: {raw}")
    return value


def source_cte(query: str, raw_dir: Path, manifest: dict) -> str:
    by_name = {table["table"]: table for table in manifest["tables"]}
    parts = []
    for table in QUERIES[query]["tables"]:
        entry = by_name[table]
        path = raw_dir / entry["file"]
        columns = "{" + ", ".join(
            f"'{column['name']}': '{column['type']}'"
            for column in entry["columns"]) + "}"
        parts.append(
            f"{table} AS (SELECT * FROM read_csv({sql_string(str(path))}, "
            f"delim='\\t', header=false, columns={columns}, quote='', "
            "escape=''))"
        )
    return "WITH " + ", ".join(parts)


def normalize_line(query: str, line: str) -> str:
    fields = line.split("\t")
    if query == "q2":
        if len(fields) != 8:
            raise RuntimeError(f"q2 sink row has {len(fields)} fields")
        try:
            amount = Decimal(fields[0])
        except InvalidOperation as error:
            raise RuntimeError(f"q2 bad decimal {fields[0]!r}") from error
        fields[0] = format(amount, ".2f")
    elif query == "q1":
        if len(fields) != 10:
            raise RuntimeError(f"q1 sink row has {len(fields)} fields")
        for index in (6, 7, 8):
            fields[index] = format(float(fields[index]), ".10f")
    elif query == "q8":
        if len(fields) != 2:
            raise RuntimeError(f"q8 sink row has {len(fields)} fields")
        fields[1] = format(float(fields[1]), ".10f")
    elif query in ("q14", "q17"):
        if len(fields) != 1:
            raise RuntimeError(f"{query} sink row has {len(fields)} fields")
        fields[0] = format(float(fields[0]), ".10f")
    return "\t".join(fields)


def read_rows(query: str, path: Path) -> list[str]:
    text = path.read_text()
    return [normalize_line(query, line)
            for line in text.splitlines() if line != ""]


def oracle_rows(query: str, con: duckdb.DuckDBPyConnection,
                cte: str) -> tuple[list[str], str]:
    rows = con.execute(cte + " " + QUERIES[query]["sql"]).fetchall()
    lines = []
    for row in rows:
        fields = []
        for value in row:
            if query == "q2" and isinstance(value, Decimal):
                fields.append(format(value, ".2f"))
            else:
                fields.append(str(value))
        lines.append("\t".join(fields))
    lines = [normalize_line(query, line) for line in lines]
    digest = hashlib.sha256("\n".join(lines).encode()).hexdigest()
    return lines, digest


def read_optional(path: Path) -> str | None:
    try:
        return path.read_text().strip()
    except OSError:
        return None


def cpu_in_list(text: str, core: int) -> bool:
    for part in text.split(","):
        bounds = part.strip().split("-")
        if len(bounds) == 2 and bounds[0].isdigit() and bounds[1].isdigit():
            if int(bounds[0]) <= core <= int(bounds[1]):
                return True
        elif part.strip().isdigit() and int(part.strip()) == core:
            return True
    return False


def numa_node(core: int) -> int | None:
    for node in sorted(Path("/sys/devices/system/node").glob("node[0-9]*")):
        text = read_optional(node / "cpulist")
        if text and cpu_in_list(text, core):
            return int(node.name[4:])
    return None


def compiler_version() -> dict:
    cc = os.environ.get("CC", "cc")
    try:
        output = subprocess.check_output(
            [cc, "--version"], text=True, stderr=subprocess.STDOUT)
        version = output.splitlines()[0].strip()
    except (OSError, subprocess.CalledProcessError):
        version = None
    return {"cc": cc, "version": version}


def host_info(core: int) -> dict:
    cpu_model = platform.machine()
    with open("/proc/cpuinfo") as handle:
        for line in handle:
            if line.startswith("model name"):
                cpu_model = line.split(":", 1)[1].strip()
                break
    return {
        "hostname": "benchmark-host",
        "cpu_model": cpu_model,
        "logical_cpus": os.cpu_count(),
        "affinity": [core],
        "smt_siblings": cpus_for(core),
        "numa_node": numa_node(core),
        "scaling_governor": read_optional(
            Path(f"/sys/devices/system/cpu/cpu{core}/cpufreq/scaling_governor")),
        "compiler": compiler_version(),
        "kernel": platform.release(),
    }


def source_files() -> dict:
    files = sorted({path for pattern in (
        "include/*.h", "src/*.c", "scripts/*.py", "tests/*.c", "tests/*.py")
        for path in ROOT.glob(pattern)} | {ROOT / "Makefile"})
    return {str(path.relative_to(ROOT)): sha_file(path) for path in files}


def native_identity(binary: Path, manifest: dict, manifest_path: Path) -> dict:
    repository = repository_identity(ROOT)
    return {
        "git_head": repository["git_head"],
        "repo_digest": repository["repo_digest"],
        "source_files_sha256": source_files(),
        "binary_sha256": sha_file(binary),
        "raw_manifest_sha256": sha_file(manifest_path),
        "raw_tables": [
            {"table": t["table"], "rows": t["rows"], "bytes": t["bytes"],
             "sha256": t["sha256"], "source_mirror": t["source_mirror"]}
            for t in manifest["tables"]
        ],
    }


def quiet_for(core: int) -> dict:
    value = core_quiet(core)
    return {"quiet": value["quiet"], "result": value}


def bench_once(binary: Path, raw_dir: Path, query: str,
               out_path: Path) -> dict:
    output = subprocess.run(
        [str(binary), str(raw_dir), query, str(out_path)],
        capture_output=True, text=True, check=False)
    if output.returncode != 0:
        raise RuntimeError(f"rel bench failed: {output.stderr[-500:]}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise RuntimeError("rel bench produced no JSON")
    value = json.loads(lines[-1])
    if value.get("elapsed_ns", 0) <= 0 or not value.get("oracle_verified"):
        raise RuntimeError("rel bench produced no verified elapsed time")
    return value


def relative_mad(values: list[int]) -> float:
    center = statistics.median(values)
    return statistics.median(abs(value - center) for value in values) / center


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--query", choices=sorted(QUERIES), required=True)
    parser.add_argument("--raw-dir", type=Path, required=True)
    parser.add_argument("--bench", type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="4GB")
    parser.add_argument("--index-dir", type=Path, default=None,
                        help="optional prebuilt row-signature search index directory")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 3 or args.rounds % 2 == 0:
        parser.error("rounds must be an odd number >= 3")
    if args.core < 0 or args.core >= (os.cpu_count() or 1):
        parser.error("core outside logical CPU range")
    raw_dir = args.raw_dir.resolve()
    binary = args.bench.resolve()
    if not binary.exists():
        parser.error(f"missing bench binary {binary}")
    search_optimized = args.index_dir is not None
    index_records = []
    if search_optimized:
        index_dir = args.index_dir.resolve()
        if not index_dir.is_dir():
            parser.error(f"missing search index directory {index_dir}")
        for path in sorted(index_dir.glob("*.sidx")):
            index_records.append({
                "name": path.name,
                "bytes": path.stat().st_size,
                "sha256": sha_file(path),
            })
        if not index_records:
            parser.error("search index directory has no *.sidx files")
        os.environ["AIGEN_REL_SEARCH_INDEX_DIR"] = str(index_dir)
    manifest = raw_manifest(raw_dir)
    query = args.query
    if manifest.get("query") != query:
        parser.error("raw manifest query does not match --query")

    os.sched_setaffinity(0, {args.core})
    con = duckdb.connect(":memory:")
    con.execute("SET threads=1")
    con.execute(f"SET memory_limit='{args.memory_limit}'")
    con.execute("SET preserve_insertion_order=false")
    cte = source_cte(query, raw_dir, manifest)
    expected, expected_sha = oracle_rows(query, con, cte)
    if not expected:
        raise SystemExit(f"{query}: empty oracle answer")
    if len(expected) > 100 and query in ("q2", "q21"):
        raise SystemExit(f"{query}: oracle exceeds LIMIT 100")

    output_dir = args.out.resolve().parent
    output_dir.mkdir(parents=True, exist_ok=True)
    ai_out = output_dir / f".rel-{query}-aigen.tsv"
    duck_out = output_dir / f".rel-{query}-duckdb.tsv"
    duck_sql = (
        f"COPY ({cte} {QUERIES[query]['sql']}) TO {sql_string(str(duck_out))} "
        "(FORMAT CSV, DELIMITER '\\t', HEADER false, QUOTE '', ESCAPE '')"
    )

    warm = bench_once(binary, raw_dir, query, ai_out)
    if read_rows(query, ai_out) != expected:
        raise SystemExit(f"{query}: ai-gen warmup answer mismatch")
    con.execute(duck_sql)
    if read_rows(query, duck_out) != expected:
        raise SystemExit(f"{query}: DuckDB warmup answer mismatch")

    before = quiet_for(args.core)
    samples = {"aigen": [], "duckdb": []}
    phases = {"compile_ns": [], "execute_ns": [], "sink_ns": []}
    for round_index in range(args.rounds):
        forward = round_index % 2 == 0
        steps = ("aigen", "duckdb") if forward else ("duckdb", "aigen")
        for step in steps:
            if step == "aigen":
                value = bench_once(binary, raw_dir, query, ai_out)
                if value["answer_rows"] != len(expected):
                    raise SystemExit(f"{query}: answer row count changed")
                if read_rows(query, ai_out) != expected:
                    raise SystemExit(f"{query}: ai-gen answer mismatch")
                samples["aigen"].append(int(value["elapsed_ns"]))
                for key in phases:
                    phases[key].append(int(value.get(key, 0)))
            else:
                start = time.perf_counter_ns()
                con.execute(duck_sql)
                elapsed = time.perf_counter_ns() - start
                if read_rows(query, duck_out) != expected:
                    raise SystemExit(f"{query}: DuckDB answer mismatch")
                samples["duckdb"].append(int(elapsed))
    after = quiet_for(args.core)
    con.close()

    medians = {name: statistics.median(values)
               for name, values in samples.items()}
    mads = {name: relative_mad(values) for name, values in samples.items()}
    host_quiet = {"before": before, "after": after,
                  "verified": before["quiet"] and after["quiet"]}
    eligible = (host_quiet["verified"] and
                all(value <= 0.10 for value in mads.values()))
    value = {
        "tool": "compare_rel_tpch",
        "engine": "aigen_rel",
        "query": query,
        "scale": manifest["scale"],
        "duckdb_version": duckdb.__version__,
        "host": host_info(args.core),
        "proto": ("raw-tsv-search-optimized-v1" if search_optimized
                  else "raw-tsv-full-chain-v1"),
        "input_manifest": {
            "path": str((raw_dir / "manifest.json").relative_to(ROOT))
            if str(raw_dir / "manifest.json").startswith(str(ROOT))
            else str(raw_dir / "manifest.json"),
            "sha256": sha_file(raw_dir / "manifest.json"),
            "alignment": manifest["alignment"],
            "tables": manifest["tables"],
        },
        "protocol": {
            "rounds": args.rounds,
            "order": "alternating paired",
            "threads": 1,
            "affinity": [args.core],
            "source_and_sink_timed": True,
            "plan_finalize_timed": True,
            "jit_prepare_timed": True,
            "oracle_work_timed": False,
            "warmup_timed": False,
            "jit_opt_level": 0,
            "search_optimized": search_optimized,
            "same_input": not search_optimized,
            "scope": (
                "Both arms read the same headerless raw TSV files. The timed "
                "window includes plan finalization, JIT preparation, raw source "
                "parse, relational pipeline execution and TSV sink for ai-gen, "
                "and SQL dispatch/planning/execution plus TSV sink for DuckDB. "
                "The pre-timer reference oracle and process startup are outside "
                "the timer."
                if not search_optimized else
                "Storage-optimized slice: the ai-gen arm additionally routes "
                "supported literal LIKE filters through a prebuilt row-signature "
                "search index sidecar and verifies candidates exactly against "
                "raw text; the DuckDB arm reads raw TSV without the sidecar. "
                "This is not the same-input fair duel protocol."
            ),
            "answer_normalization": (
                "exact rows; q2 decimal fields canonicalized to two places; "
                "q1 averages, q8 mkt_share, q14 promo_revenue and q17 "
                "avg_yearly canonicalized to ten decimal places; other "
                "fields exact strings, integers and decimals"),
        },
        "protocol_class": ("search-optimized-slice" if search_optimized
                           else "fair-same-input"),
        "fair_same_input": not search_optimized,
        "exact": True,
        "answer_rows": len(expected),
        "answer_sha256": expected_sha,
        "samples_ns": samples,
        "phase_median_ns": {
            key: statistics.median(values) if values else 0
            for key, values in phases.items()
        },
        "warmup_ns": warm.get("elapsed_ns"),
        "median_ns": medians,
        "relative_mad": mads,
        "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
        "host_quiet": host_quiet,
        "eligible": eligible,
        "source_identity": native_identity(
            binary, manifest, raw_dir / "manifest.json"),
        "scope": (
            "Native full-chain fair duel: identical raw TSV inputs, exact "
            "typed semantics, plan-driven JIT pipeline and streaming sink."
            if not search_optimized else
            "Search-optimized vertical slice: optional prebuilt row-signature "
            "sidecar index with exact raw-text verification; separate from the "
            "same-input fair duel protocol."
        ),
    }
    if search_optimized:
        value["search_index"] = {
            "directory": str(args.index_dir.resolve()),
            "files": index_records,
            "total_bytes": sum(item["bytes"] for item in index_records),
            "same_input": False,
            "note": (
                "Index is derived from the same raw TSV manifest and validated "
                "against row count/raw byte size/field metadata at open; "
                "missing or stale indexes fall back to full raw scans."
            ),
        }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({
        "query": query,
        "scale": manifest["scale"],
        "median_ns": medians,
        "relative_mad": mads,
        "aigen_over_duckdb": value["aigen_over_duckdb"],
        "eligible": eligible,
        "answer_rows": len(expected),
    }))


if __name__ == "__main__":
    main()
