#!/usr/bin/env python3
"""Paired input-aligned comparison for Q2, Q20 and Q21.

Both engines read the same raw headerless TSV files, execute standard SQL
semantics, and write the result rows to a TSV sink. Source parsing, query
execution and sink writing are all inside the timed window for both arms.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import platform
import statistics
import subprocess
import sys
import time
from decimal import Decimal, InvalidOperation
from pathlib import Path

import duckdb

FAIR_ROOT = Path(__file__).resolve().parents[1]
ROOT = FAIR_ROOT.parent
sys.path.insert(0, str(ROOT / "scripts"))
from q6_protocol import cpus_for, quiet as core_quiet
from source_identity import repository_identity, sha_file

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

QUERIES = {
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


def fair_identity(binary: Path, manifest: dict, manifest_path: Path) -> dict:
    files = sorted(set(FAIR_ROOT.glob("include/*.h")) |
                   set(FAIR_ROOT.glob("src/*.c")) |
                   set(FAIR_ROOT.glob("scripts/*.py")) |
                   {FAIR_ROOT / "Makefile"})
    files_sha = {str(path.relative_to(ROOT)): sha_file(path) for path in files}
    fair_digest = hashlib.sha256(
        "\n".join(f"{name} {digest}" for name, digest in sorted(files_sha.items()))
        .encode()).hexdigest()
    repository = repository_identity(ROOT)
    return {
        "git_head": repository["git_head"],
        "repo_digest": repository["repo_digest"],
        "fair_files_sha256": files_sha,
        "fair_source_digest": fair_digest,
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


def bench_once(binary: Path, raw_dir: Path, query: str, out_path: Path) -> dict:
    output = subprocess.run(
        [str(binary), str(raw_dir), query, str(out_path)],
        capture_output=True, text=True, check=False)
    if output.returncode != 0:
        raise RuntimeError(f"fair bench failed: {output.stderr[-500:]}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise RuntimeError("fair bench produced no JSON")
    value = json.loads(lines[-1])
    if value.get("elapsed_ns", 0) <= 0:
        raise RuntimeError("fair bench produced no elapsed time")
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
    ai_out = output_dir / f".fair-{query}-aigen.tsv"
    duck_out = output_dir / f".fair-{query}-duckdb.tsv"
    duck_sql = (
        f"COPY ({cte} {QUERIES[query]['sql']}) TO {sql_string(str(duck_out))} "
        "(FORMAT CSV, DELIMITER '\\t', HEADER false, QUOTE '', ESCAPE '')"
    )

    # Warm both paths before the quiet gate and paired rounds.
    bench_once(binary, raw_dir, query, ai_out)
    if read_rows(query, ai_out) != expected:
        raise SystemExit(f"{query}: ai-gen warmup answer mismatch")
    con.execute(duck_sql)
    if read_rows(query, duck_out) != expected:
        raise SystemExit(f"{query}: DuckDB warmup answer mismatch")

    before = quiet_for(args.core)
    samples = {"aigen": [], "duckdb": []}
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
        "tool": "compare_fair_tpch",
        "query": query,
        "scale": manifest["scale"],
        "duckdb_version": duckdb.__version__,
        "host": host_info(args.core),
        "proto": "raw-tsv-v1",
        "input_manifest": {
            "path": str((raw_dir / "manifest.json").relative_to(ROOT))
            if (raw_dir / "manifest.json").is_relative_to(ROOT)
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
            "loading_parsing_timed": True,
            "source_and_sink_timed": True,
            "oracle_work_timed": False,
            "warmup_timed": False,
            "scope": (
                "Both arms read the same headerless raw TSV files. The timed "
                "window includes source parse, standard query semantics and TSV "
                "sink write for ai-gen and for DuckDB COPY. DuckDB SQL "
                "dispatch/plan/execution and sink write are included; ai-gen "
                "process startup is excluded. Oracle fetch is outside timing."
            ),
            "answer_normalization": "exact rows; q2 decimal fields canonicalized to two places",
        },
        "exact": True,
        "answer_rows": len(expected),
        "answer_sha256": expected_sha,
        "samples_ns": samples,
        "median_ns": medians,
        "relative_mad": mads,
        "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
        "host_quiet": host_quiet,
        "eligible": eligible,
        "source_identity": fair_identity(binary, manifest, raw_dir / "manifest.json"),
        "scope": (
            "Input-aligned fair arm: identical raw TSV source, runtime query "
            "semantics without precomputed closures, and timed TSV sink for "
            "both engines."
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
