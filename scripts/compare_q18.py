#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q18.

One dense admitted pass groups lineitem quantity by order, carries customer,
orderdate and totalprice, filters sum quantity above 300 and keeps the top 100
by totalprice descending then orderdate ascending; DuckDB runs the standard
three-table Q18 SQL and customer names are checked from the customer mirror.

    python3 scripts/compare_q18.py \
        --customer-parquet .tmp/q10_customer_sf1.parquet \
        --orders-parquet .tmp/q18_orders_sf1.parquet \
        --lineitem-parquet .tmp/q18_li_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --orders .tmp/q18_orders_sf1.aigen \
        --lineitem .tmp/q18_li_sf1.aigen
"""

import argparse
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import time
from decimal import Decimal

import duckdb

from q6_protocol import cpus_for, quiet as core_quiet
from source_identity import repository_identity, sha_file

Q18_SQL = """
SELECT c_name, c_custkey, o_orderkey, o_orderdate, o_totalprice,
       sum(l_quantity) AS sum_quantity
FROM customer, orders, lineitem
WHERE o_orderkey = l_orderkey
  AND c_custkey = o_custkey
  AND o_orderkey IN (
    SELECT l_orderkey FROM lineitem GROUP BY l_orderkey
    HAVING sum(l_quantity) > 300
  )
GROUP BY c_name, c_custkey, o_orderkey, o_orderdate, o_totalprice
ORDER BY o_totalprice DESC, o_orderdate
LIMIT 100
"""


def median(values):
    return statistics.median(values)


def relative_mad(values):
    center = statistics.median(values)
    return statistics.median(abs(value - center) for value in values) / center


def host_info(cores):
    cpu_model = platform.machine()
    with open("/proc/cpuinfo") as handle:
        for line in handle:
            if line.startswith("model name"):
                cpu_model = line.split(":", 1)[1].strip()
                break
    siblings = sorted({cpu for core in cores for cpu in cpus_for(core)})
    return {"hostname": "benchmark-host", "model": cpu_model,
            "cpu_model": cpu_model, "logical_cpus": os.cpu_count(),
            "affinity": list(cores), "smt_siblings": siblings,
            "kernel": platform.release()}


def quiet_for(cores):
    per_core = {str(core): core_quiet(core) for core in cores}
    return {"quiet": all(value["quiet"] for value in per_core.values()),
            "cores": per_core}


def parse_q18_answer(text):
    rows = []
    for token in (text or "").split():
        parts = token.split(":")
        if len(parts) != 5:
            raise ValueError(f"malformed Q18 answer token {token!r}")
        rows.append(tuple(int(part) for part in parts))
    if not rows:
        raise ValueError("empty Q18 answer")
    return rows


def duckdb_atoms(value):
    return int(Decimal(str(value)) * 100)


def bench_once(binary, orders, lineitem, capacity):
    command = [binary, orders, lineitem, "--query", "q18",
               "--capacity", str(capacity), "--repeats", "1"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise SystemExit("aigen_join_bench produced no JSON output")
    return json.loads(lines[-1])


def duckdb_once(con, sql):
    start = time.perf_counter_ns()
    rows = con.execute(sql).fetchall()
    return time.perf_counter_ns() - start, rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--customer-parquet", required=True)
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--orders", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 21)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="4GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q18 comparison currently measures the single-thread kernel")
    if not math.isfinite(args.margin) or not 0 < args.margin <= 100:
        parser.error("margin must be a finite percentage in (0,100]")
    if args.repeats < 3:
        parser.error("at least three paired rounds are required")
    cores = [args.core]
    if any(cpu >= os.cpu_count() for cpu in cores):
        parser.error(f"core range {cores} exceeds logical CPUs")
    os.sched_setaffinity(0, set(cores))
    host = host_info(cores)
    load_samples = [os.getloadavg()[0]]
    before_quiet = quiet_for(cores)
    for _ in range(25):
        if before_quiet["quiet"]:
            break
        time.sleep(0.2)
        before_quiet = quiet_for(cores)

    con = duckdb.connect(":memory:")
    con.execute("SET threads=1")
    con.execute(f"SET memory_limit='{args.memory_limit}'")
    con.execute("SET preserve_insertion_order=false")
    for table, path in (
        ("customer", args.customer_parquet),
        ("orders", args.orders_parquet),
        ("lineitem", args.lineitem_parquet),
    ):
        con.execute(f"CREATE TABLE {table} AS SELECT * FROM read_parquet('{path}')")
    names = {int(key): str(name) for key, name in con.execute(
        "SELECT c_custkey, c_name FROM customer").fetchall()}
    oracle_rows = con.execute(Q18_SQL).fetchall()
    expected = [
        (int(row[1]), int(row[2]), int(row[3]),
         duckdb_atoms(row[4]), duckdb_atoms(row[5]))
        for row in oracle_rows
    ]
    expected_names = {int(row[1]): str(row[0]) for row in oracle_rows}
    problems = []
    if not 1 <= len(expected) <= 100:
        problems.append(
            f"DuckDB Q18 returned {len(expected)} rows outside the 1..100 range")

    ours = []
    theirs = []
    kernel_answer = ""
    last = None
    answer_checked = not problems
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                last = bench_once(args.bench, args.orders, args.lineitem,
                                  args.capacity)
                if last.get("query") != "q18":
                    problems.append(f"bench query {last.get('query')!r} is not q18")
                    answer_checked = False
                if last.get("mismatched_groups"):
                    problems.append("Q18 kernel groups mismatch reference")
                    answer_checked = False
                kernel_answer = last.get("kernel_answer", "")
                try:
                    ours_rows = parse_q18_answer(kernel_answer)
                except ValueError as error:
                    problems.append(str(error))
                    answer_checked = False
                    ours_rows = []
                if ours_rows != expected:
                    problems.append(
                        f"Q18 answer mismatch: {len(ours_rows)} rows vs {len(expected)}")
                    for index, (ours_row, expected_row) in enumerate(
                            zip(ours_rows, expected)):
                        if ours_row != expected_row:
                            problems.append(
                                f"first diff row {index}: ours {ours_row} vs duckdb {expected_row}")
                            break
                    answer_checked = False
                for row in ours_rows:
                    if names.get(row[0]) != expected_names.get(row[0]):
                        problems.append(
                            f"c_name mismatch for custkey {row[0]}: "
                            f"{names.get(row[0])} vs {expected_names.get(row[0])}")
                        answer_checked = False
                        break
                ours.append(last.get("total_median_ns",
                                     last["kernel_median_ns"]))
            else:
                elapsed, rows = duckdb_once(con, Q18_SQL)
                theirs.append(elapsed)
                if len(rows) != len(expected):
                    problems.append("DuckDB Q18 row count changed")
        load_samples.append(os.getloadavg()[0])
    after_quiet = quiet_for(cores)
    con.close()

    ours_ns = median(ours)
    theirs_ns = median(theirs)
    aigen_mad = relative_mad(ours)
    duckdb_mad = relative_mad(theirs)
    host_quiet = {"before": before_quiet, "after": after_quiet,
                  "verified": before_quiet["quiet"] and after_quiet["quiet"]}
    stable = max(aigen_mad, duckdb_mad) <= 0.10
    eligible = host_quiet["verified"] and stable and not problems and answer_checked
    binary_sha256 = sha_file(Path(args.bench))
    lane_path = Path(__file__).resolve().parents[2] / "jitkit/build/libjitkit.a"
    identity = repository_identity()
    last = last or {}

    report = {
        "schema": 1,
        "tool": "compare_q18",
        "query": "q18",
        "host": {**host, "load1_samples": load_samples},
        "host_quiet": host_quiet,
        "source_identity": identity,
        "binary_sha256": binary_sha256,
        "lane_sha256": sha_file(lane_path) if lane_path.is_file() else None,
        "engine_config": {
            "duckdb_version": duckdb.__version__,
            "aigen_binary_sha256": binary_sha256,
            "aigen_workers": 1,
            "duckdb_threads": 1,
            "core": args.core,
            "cores": cores,
            "capacity": args.capacity,
            "memory_limit": args.memory_limit,
            "preserve_insertion_order": False,
            "llvm": "14",
            "opt_level": 3,
            "compact_sums": last.get("compact_sums") == 1,
            "compact_counts": last.get("compact_counts") == 1,
            "sorted_merge": last.get("sorted_merge") == 1,
            "build_mask": last.get("build_mask", 0),
            "skip_mask": last.get("skip_mask", 0),
            "match_mask": last.get("match_mask", 0),
            "probe_skip_block": last.get("probe_skip_block", 0),
            "carried_columns": ["o_custkey", "o_orderdate", "o_totalprice_cents"],
            "aggregates": 1,
            "layout_policy": "dynamic-compact",
        },
        "protocol": {"paired_rounds": args.repeats,
                     "grid_visits_per_arm": 1,
                     "max_relative_mad": 0.10, "margin_percent": args.margin,
                     "timed_protocol_verified": False,
                     "order": "alternating paired",
                     "pairing": "forward on even rounds, reversed on odd",
                     "threads": 1, "live_lanes": 1, "cores": cores,
                     "load_compile_oracle_warmup_timed": False,
                     "quiet_minimum_idle": 0.95},
        "paired": {
            "ratios": [left / right for left, right in zip(ours, theirs)],
            "median_ratio": ours_ns / theirs_ns,
            "aigen_wins": sum(left < right for left, right in zip(ours, theirs)),
            "aigen_relative_mad": aigen_mad,
            "duckdb_relative_mad": duckdb_mad,
        },
        "median_ns": {"aigen": ours_ns, "duckdb": theirs_ns},
        "relative_mad": {"aigen": aigen_mad, "duckdb": duckdb_mad},
        "measurement_status": "qualified" if eligible else "unresolved",
        "eligible": eligible,
        "datasets": {
            "orders": os.path.basename(args.orders),
            "lineitem": os.path.basename(args.lineitem),
        },
        "aigen": {
            "arm": "kernel",
            "workload": last.get("workload"),
            "hardware": last.get("hardware"),
            "median_ns": ours_ns,
            "samples_ns": ours,
            "reference_median_ns": last.get("reference_median_ns"),
            "groups": last.get("groups"),
            "joined_rows": last.get("joined_rows"),
            "digest": last.get("kernel_digest"),
            "mismatched_groups": last.get("mismatched_groups"),
            "object_bytes": last.get("object_bytes"),
            "answer": kernel_answer,
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "answer": [
                {
                    "c_name": expected_names.get(custkey),
                    "c_custkey": custkey,
                    "o_orderkey": orderkey,
                    "o_orderdate": orderdate,
                    "o_totalprice_cents": totalprice,
                    "sum_quantity_cents": qty,
                }
                for custkey, orderkey, orderdate, totalprice, qty in expected
            ],
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "orders carry custkey, day orderdate and integer totalprice cents; "
            "lineitem carries integer quantity cents; customer names are "
            "checked from the customer parquet mirror against DuckDB rows",
            "our arm groups quantity by orderkey with three carried columns, "
            "filters sum quantity above 300 and selects top 100 by totalprice "
            "descending then orderdate ascending with orderkey tie-break",
            "both arms are single-thread and pinned to the same core; our arm "
            "times the generated kernel with sorted-merge output while DuckDB "
            "times SQL execution",
        ],
    }
    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
