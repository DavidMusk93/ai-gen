#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q13.

Every customer is a sorted-merge build group, so unmatched customers emit
dense groups with count 0; the generic COUNT aggregate reproduces the LEFT
OUTER JOIN order-count distribution and the formatter sorts by custdist then
c_count descending. DuckDB runs the standard Q13 SQL over raw Parquet mirrors.

    python3 scripts/compare_q13.py \
        --customer-parquet .tmp/q10_customer_sf1.parquet \
        --orders-parquet .tmp/q13_orders_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --customer .tmp/q13_customer_sf1.aigen \
        --orders .tmp/q13_orders_sf1.aigen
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

Q13_SQL = """
WITH c_orders AS (
  SELECT c.c_custkey AS c_custkey, count(o.o_orderkey) AS c_count
  FROM customer c
  LEFT OUTER JOIN orders o
    ON c.c_custkey = o.o_custkey
   AND o.o_comment NOT LIKE '%special%requests%'
  GROUP BY c.c_custkey
)
SELECT c_count, count(*) AS custdist
FROM c_orders
GROUP BY c_count
ORDER BY custdist DESC, c_count DESC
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


def parse_q13_answer(text):
    rows = []
    for token in (text or "").split():
        parts = token.split(":")
        if len(parts) != 2:
            raise ValueError(f"malformed Q13 answer token {token!r}")
        count = int(parts[0])
        custdist = int(parts[1])
        if count < 0 or custdist < 0:
            raise ValueError(f"negative Q13 answer token {token!r}")
        rows.append((count, custdist))
    if not rows:
        raise ValueError("empty Q13 answer")
    return rows


def bench_once(binary, customer, orders, capacity):
    command = [binary, customer, orders, "--query", "q13",
               "--capacity", str(capacity), "--repeats", "1"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise SystemExit("aigen_join_bench produced no JSON output")
    return json.loads(lines[-1])


def duckdb_once(con):
    start = time.perf_counter_ns()
    rows = con.execute(Q13_SQL).fetchall()
    return time.perf_counter_ns() - start, rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--customer-parquet", required=True)
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--customer", required=True)
    parser.add_argument("--orders", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q13 comparison currently measures the single-thread kernel")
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
    ):
        con.execute(f"CREATE TABLE {table} AS SELECT * FROM read_parquet('{path}')")
    oracle_rows = con.execute(Q13_SQL).fetchall()
    expected = [(int(row[0]), int(row[1])) for row in oracle_rows]
    problems = []
    if not expected:
        problems.append("DuckDB Q13 returned no rows")
    if len({count for count, _ in expected}) != len(expected):
        problems.append("DuckDB Q13 returned duplicate c_count rows")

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
                last = bench_once(args.bench, args.customer, args.orders,
                                  args.capacity)
                if last.get("query") != "q13":
                    problems.append(f"bench query {last.get('query')!r} is not q13")
                    answer_checked = False
                if last.get("mismatched_groups"):
                    problems.append("Q13 kernel groups mismatch reference")
                    answer_checked = False
                kernel_answer = last.get("kernel_answer", "")
                try:
                    our_rows = parse_q13_answer(kernel_answer)
                except ValueError as error:
                    problems.append(str(error))
                    answer_checked = False
                    our_rows = []
                if our_rows != expected:
                    problems.append(f"Q13 answer: ours {our_rows} vs duckdb {expected}")
                    answer_checked = False
                ours.append(last.get("total_median_ns",
                                     last["kernel_median_ns"]))
            else:
                elapsed, rows = duckdb_once(con)
                theirs.append(elapsed)
                if [(int(row[0]), int(row[1])) for row in rows] != expected:
                    problems.append("DuckDB Q13 answer changed")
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
        "tool": "compare_q13",
        "query": "q13",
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
            "defer_group_accum": last.get("defer_group_accum") == 1,
            "build_mask": last.get("build_mask", 0),
            "build_mask_fast": last.get("build_mask_fast", 0),
            "build_mask_vec": last.get("build_mask_vec", 0),
            "skip_mask": last.get("skip_mask", 0),
            "match_mask": last.get("match_mask", 0),
            "wide_skip": last.get("wide_skip", 0),
            "probe_skip_block": last.get("probe_skip_block", 0),
            "probe_skip_binary": last.get("probe_skip_binary", 0),
            "match_prefetch": last.get("match_prefetch", 0),
            "aggregates": 1,
            "aggregate_kind": "count",
            "left_join_zero_groups": True,
            "layout_policy": "dynamic-compact",
        },
        "protocol": {"paired_rounds": args.repeats,
                     "grid_visits_per_arm": 1,
                     "max_relative_mad": 0.10,
                     "margin_percent": args.margin,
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
            "customer": os.path.basename(args.customer),
            "orders": os.path.basename(args.orders),
            "customer_parquet": os.path.basename(args.customer_parquet),
            "orders_parquet": os.path.basename(args.orders_parquet),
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
            "answer": [{"c_count": count, "custdist": custdist}
                       for count, custdist in expected],
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm times one admitted sorted-merge COUNT kernel over all "
            "customer c_custkey build groups and comment-flag filtered orders "
            "clustered by o_custkey; unmatched groups stay in the dense output "
            "with count zero and the formatter folds the c_count histogram",
            "DuckDB executes the standard Q13 LEFT OUTER JOIN plus comment "
            "exclusion, per-customer count, histogram and descending order",
            "both arms are single-thread and pinned to the same core; Q13 has "
            "100% build selectivity and high match density, so the existing "
            "dynamic admission selects dense match/skip masks and deferred "
            "group count accumulation",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
