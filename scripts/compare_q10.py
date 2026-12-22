#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q10.

Both sides compute the same query over the same rows: orders in the
1993-10-01..1994-01-01 quarter joined with 'R' returnflag lineitems, revenue
folded by customer, and the top 20 customers ordered by revenue descending.
The kernel groups by orderkey with exact scale-10000 revenue atoms and carried
o_custkey; the script folds those groups by customer and checks the ordered
top-20 (custkey, atom) list against DuckDB's standard DECIMAL query, including
the customer/nation attributes determined by the winning keys.

    python3 scripts/compare_q10.py \
        --orders-parquet .tmp/ordc_sf1.parquet \
        --lineitem-parquet .tmp/q10_li_sf1.parquet \
        --customer-parquet .tmp/q10_customer_sf1.parquet \
        --nation-parquet .tmp/q10_nation_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --orders .tmp/ordc_sf1.aigen \
        --lineitem .tmp/q10_li_sf1.aigen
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

Q10_SQL = """
SELECT c_custkey,
       c_name,
       sum(CAST(l_extendedprice AS DECIMAL(15,2)) *
           (CAST(1 AS DECIMAL(4,2)) - CAST(l_discount AS DECIMAL(4,2)))) AS revenue,
       c_acctbal,
       n_name,
       c_address,
       c_phone,
       c_comment
FROM customer, orders, lineitem, nation
WHERE c_custkey = o_custkey
  AND l_orderkey = o_orderkey
  AND o_orderdate >= ?
  AND o_orderdate < ?
  AND l_returnflag = 'R'
  AND c_nationkey = n_nationkey
GROUP BY c_custkey, c_name, c_comment, c_acctbal, c_phone, n_name, c_address
ORDER BY revenue DESC
LIMIT 20
"""

# TPC-H Q10 fixed range: o_orderdate in [1993-10-01, 1994-01-01), encoded as
# days since 1970-01-01 matching export_tpch.py.
Q10_PARAMS = [8674, 8766]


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


def parse_q10_answer(text):
    rows = []
    for token in (text or "").split():
        parts = token.split(":")
        if len(parts) != 2:
            raise ValueError(f"malformed Q10 answer token {token!r}")
        rows.append((int(parts[0]), int(parts[1])))
    if not rows:
        raise ValueError("empty Q10 answer")
    return rows


def duckdb_atoms(value):
    return int(Decimal(str(value)) * 10000)


def normalize_top20(rows):
    return sorted(rows, key=lambda row: (-row[1], row[0]))


def bench_once(binary, orders, lineitem, capacity):
    command = [binary, orders, lineitem, "--query", "q10",
               "--capacity", str(capacity), "--repeats", "1"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise SystemExit("aigen_join_bench produced no JSON output")
    return json.loads(lines[-1])


def duckdb_once(con, sql, params):
    start = time.perf_counter_ns()
    rows = con.execute(sql, params).fetchall()
    return time.perf_counter_ns() - start, rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--customer-parquet", required=True)
    parser.add_argument("--nation-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--orders", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q10 comparison currently measures the single-thread kernel")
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
    con.execute(
        f"CREATE TABLE orders AS SELECT * FROM "
        f"read_parquet('{args.orders_parquet}')")
    con.execute(
        f"CREATE TABLE lineitem AS SELECT * FROM "
        f"read_parquet('{args.lineitem_parquet}')")
    con.execute(
        f"CREATE TABLE customer AS SELECT * FROM "
        f"read_parquet('{args.customer_parquet}')")
    con.execute(
        f"CREATE TABLE nation AS SELECT * FROM "
        f"read_parquet('{args.nation_parquet}')")
    customer_count, customer_distinct = con.execute(
        "SELECT count(*), count(DISTINCT c_custkey) FROM customer").fetchone()
    customer_pk_unique = customer_count == customer_distinct
    con.execute(Q10_SQL, Q10_PARAMS).fetchall()

    ours = []
    theirs = []
    duck_rows = None
    bench_last = None
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                bench_last = bench_once(args.bench, args.orders, args.lineitem,
                                        args.capacity)
                ours.append(bench_last.get("total_median_ns",
                                           bench_last["kernel_median_ns"]))
            else:
                elapsed, duck_rows = duckdb_once(con, Q10_SQL, Q10_PARAMS)
                theirs.append(elapsed)
        load_samples.append(os.getloadavg()[0])
    after_quiet = quiet_for(cores)
    con.close()
    bench = bench_last

    problems = []
    if not customer_pk_unique:
        problems.append("customer primary-key admission failed")
    if bench.get("query") != "q10":
        problems.append(f"bench query {bench.get('query')!r} is not q10")
    if bench.get("mismatched_groups"):
        problems.append("kernel groups do not match the plan reference")
    kernel_answer = bench.get("kernel_answer") or ""
    answer_checked = bool(kernel_answer.strip())
    our_rows = []
    duck_answer_rows = []
    if answer_checked:
        try:
            our_rows = parse_q10_answer(kernel_answer)
        except ValueError as error:
            problems.append(str(error))
            answer_checked = False
        else:
            if not duck_rows:
                problems.append("DuckDB Q10 returned no rows")
                answer_checked = False
            else:
                duck_answer_rows = [
                    {"c_custkey": int(row[0]),
                     "total_revenue_atoms": duckdb_atoms(row[2]),
                     "c_name": str(row[1]),
                     "n_name": str(row[4])}
                    for row in duck_rows
                ]
                duck_pairs = [
                    (item["c_custkey"], item["total_revenue_atoms"])
                    for item in duck_answer_rows
                ]
                if normalize_top20(our_rows) != normalize_top20(duck_pairs):
                    problems.append(
                        f"top-20 revenue rows differ: ours {our_rows} vs "
                        f"duckdb {duck_pairs}")
                if len(duck_pairs) != len(set(key for key, _ in duck_pairs)):
                    problems.append("DuckDB Q10 returned duplicate customer keys")
    else:
        problems.append("bench did not provide a Q10 top-20 answer")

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

    report = {
        "schema": 1,
        "tool": "compare_q10",
        "query": "q10",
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
            "date_bounds_days": Q10_PARAMS,
            "memory_limit": args.memory_limit,
            "preserve_insertion_order": False,
            "llvm": "14",
            "opt_level": 3,
            "compact_sums": bench.get("compact_sums") == 1,
            "compact_counts": bench.get("compact_counts") == 1,
            "sorted_merge": bench.get("sorted_merge") == 1,
            "build_mask": bench.get("build_mask", 0),
            "build_mask_fast": bench.get("build_mask_fast", 0),
            "build_mask_vec": bench.get("build_mask_vec", 0),
            "skip_mask": bench.get("skip_mask", 0),
            "match_mask": bench.get("match_mask", 0),
            "carried_columns": ["o_custkey"],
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
            "customer": os.path.basename(args.customer_parquet),
            "nation": os.path.basename(args.nation_parquet),
        },
        "aigen": {
            "arm": "kernel",
            "workload": bench.get("workload"),
            "hardware": bench.get("hardware"),
            "median_ns": ours_ns,
            "samples_ns": ours,
            "reference_median_ns": bench.get("reference_median_ns"),
            "groups": bench.get("groups"),
            "joined_rows": bench.get("joined_rows"),
            "digest": bench.get("kernel_digest"),
            "mismatched_groups": bench.get("mismatched_groups"),
            "object_bytes": bench.get("object_bytes"),
            "answer": kernel_answer,
            "top20": [{"c_custkey": key, "total_revenue_atoms": atoms}
                      for key, atoms in our_rows],
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "answer": duck_answer_rows,
            "winner_attributes": duck_answer_rows[0] if duck_answer_rows else None,
        },
        "customer_pk_unique": customer_pk_unique,
        "top20_count": len(our_rows),
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm executes the complete TPC-H Q10 join/aggregate shape: the "
            "quarter orderdate range filters build orders, the 'R' returnflag "
            "filters probe lineitems, per-order exact revenue atoms are folded "
            "by carried o_custkey to the top-20 customers; customer/nation "
            "attributes are a primary-key projection checked from the same "
            "winning keys",
            "DuckDB executes the standard Q10 four-table SQL with exact DECIMAL "
            "revenue, customer/nation grouping, revenue ordering and LIMIT 20",
            "both arms are single-thread and pinned to the same core; our arm "
            "times the generated kernel with sorted-merge sparse build output, "
            "while DuckDB times SQL execution",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
