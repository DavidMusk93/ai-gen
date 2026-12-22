#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q4.

Both sides compute the same query over the same rows: orders joined with
lineitem on orderkey inside a calendar-quarter orderdate range with
l_commitdate < l_receiptdate, counting qualifying orders per order priority.
The kernel groups by orderkey (one dense group per passing order with a
lineitem predicate count and the carried order priority); the script folds
those groups by priority exactly as SQL's outer GROUP BY does.

    python3 scripts/compare_q4.py \
        --orders-parquet .tmp/q4_orders_sf1.parquet \
        --lineitem-parquet .tmp/q4_li_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --orders .tmp/q4_orders_sf1.aigen \
        --lineitem .tmp/q4_li_sf1.aigen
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

import duckdb

from q6_protocol import cpus_for, quiet as core_quiet
from source_identity import repository_identity, sha_file

Q4_SQL = """
SELECT o_orderpriority,
       count(*) AS order_count
FROM orders
WHERE o_orderdate >= ?
  AND o_orderdate < ?
  AND EXISTS (SELECT * FROM lineitem
              WHERE l_orderkey = o_orderkey
                AND l_commitdate < l_receiptdate)
GROUP BY o_orderpriority
ORDER BY o_orderpriority
"""

# TPC-H Q4 literals DATE '1993-07-01' and DATE '1993-10-01' encoded as days
# since 1970-01-01, matching the encoded parquet/binary columns.
Q4_PARAMS = [8582, 8674]


def median(values):
    ordered = sorted(values)
    return ordered[len(ordered) // 2]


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


def bench_once(binary, orders, lineitem, capacity):
    command = [binary, orders, lineitem, "--query", "q4",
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


def answer_map(text):
    result = {}
    for token in (text or "").split():
        key, count = token.split(":")
        result[ord(key[0])] = int(count)
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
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
        parser.error("TPC-H Q4 comparison currently measures the single-thread kernel")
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
    con.execute(f"CREATE TABLE orders AS SELECT * FROM read_parquet('{args.orders_parquet}')")
    con.execute(f"CREATE TABLE lineitem AS SELECT * FROM read_parquet('{args.lineitem_parquet}')")
    con.execute(Q4_SQL, Q4_PARAMS).fetchall()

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
                elapsed, duck_rows = duckdb_once(con, Q4_SQL, Q4_PARAMS)
                theirs.append(elapsed)
        load_samples.append(os.getloadavg()[0])
    after_quiet = quiet_for(cores)
    con.close()
    bench = bench_last

    problems = []
    if bench.get("query") != "q4":
        problems.append(f"bench query {bench.get('query')!r} is not q4")
    if bench.get("mismatched_groups"):
        problems.append("kernel groups do not match the plan reference")
    kernel_answer = bench.get("kernel_answer") or ""
    answer_checked = bool(kernel_answer.strip())
    if answer_checked:
        ours_map = answer_map(kernel_answer)
        theirs_map = {int(row[0]): int(row[1]) for row in duck_rows}
        if ours_map != theirs_map:
            problems.append(f"priority counts: ours {ours_map} vs duckdb {theirs_map}")
    else:
        problems.append("bench did not provide a Q4 priority answer")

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
        "tool": "compare_q4",
        "query": "q4",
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
            "date_bounds_days": Q4_PARAMS,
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
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "answer": {int(k): int(v) for k, v in duck_rows},
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm executes the complete TPC-H Q4 join over encoded orders and "
            "lineitem, including the column-to-column l_commitdate < l_receiptdate "
            "predicate, then folds build-keyed groups by order priority",
            "DuckDB executes the same TPC-H Q4 semi-join EXISTS query, including "
            "grouping by order priority and ordering the result",
            "both arms are single-thread and pinned to the same core; our arm "
            "includes the generated kernel run with sorted-merge dense output, "
            "while DuckDB times SQL execution",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
