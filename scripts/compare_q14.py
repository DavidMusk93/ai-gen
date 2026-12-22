#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q14.

Both sides sum exact revenue atoms (extendedprice * (1-discount) scaled by
10000) over the 1995-09-01..1995-10-01 shipdate range. The ai-gen arm runs the
two admitted partkey sorted-merge joins (all parts for total revenue, PROMO
types only for promo revenue) and reports their combined timed kernel work.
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

Q14_SQL = """
SELECT
  sum(CASE WHEN p_type LIKE 'PROMO%'
           THEN CAST(l_extendedprice AS DECIMAL(15,2)) *
                (CAST(1 AS DECIMAL(4,2)) - CAST(l_discount AS DECIMAL(4,2)))
           ELSE 0 END) AS promo_revenue,
  sum(CAST(l_extendedprice AS DECIMAL(15,2)) *
      (CAST(1 AS DECIMAL(4,2)) - CAST(l_discount AS DECIMAL(4,2)))) AS total_revenue
FROM q14_part p JOIN q14_lineitem l ON p.p_partkey = l.l_partkey
WHERE l.l_shipdate >= ? AND l.l_shipdate < ?
"""

# TPC-H Q14 fixed range: l_shipdate in [1995-09-01, 1995-10-01), encoded as
# days since 1970-01-01 matching export_tpch.py.
Q14_PARAMS = [9374, 9404]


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


def bench_once(binary, part, lineitem, capacity, promo=False):
    command = [binary, part, lineitem, "--query", "q14",
               "--promo", "1" if promo else "0",
               "--capacity", str(capacity), "--repeats", "1"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise SystemExit("aigen_join_bench produced no JSON output")
    return json.loads(lines[-1])


def flow_once(binary, flow_path):
    command = [binary, flow_path, "q14", "vector"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_flow_bench exited {output.returncode}")
    ready = None
    run = None
    for line in output.stdout.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        item = json.loads(line)
        if item.get("ready"):
            ready = item
        elif "elapsed_ns" in item:
            run = item
    if ready is None or run is None:
        raise SystemExit("aigen_flow_bench produced incomplete JSON output")
    return ready, run


def duckdb_once(con, sql, params):
    start = time.perf_counter_ns()
    rows = con.execute(sql, params).fetchall()
    return time.perf_counter_ns() - start, rows


def parse_int(text):
    try:
        return int((text or "").strip())
    except ValueError:
        return None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--part-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--flow-bench", required=True)
    parser.add_argument("--flow", required=True)
    parser.add_argument("--part", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q14 comparison currently measures the single-thread kernel")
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
    con.execute(f"CREATE TABLE q14_part AS SELECT * FROM read_parquet('{args.part_parquet}')")
    con.execute(f"CREATE TABLE q14_lineitem AS SELECT * FROM read_parquet('{args.lineitem_parquet}')")
    oracle = con.execute(Q14_SQL, Q14_PARAMS).fetchone()
    expected_promo = int(Decimal(str(oracle[0])) * 10000)
    expected_total = int(Decimal(str(oracle[1])) * 10000)
    if expected_total <= 0:
        raise SystemExit("Q14 total revenue is not positive")
    # Join-elimination admission: part is unique on p_partkey and every lineitem
    # partkey exists in part, so the inner join preserves total-revenue rows.
    unique_parts = con.execute(
        "SELECT count(*), count(DISTINCT p_partkey) FROM q14_part").fetchone()
    unmatched = con.execute(
        "SELECT count(*) FROM q14_lineitem l LEFT JOIN q14_part p "
        "ON l.l_partkey = p.p_partkey "
        "WHERE l.l_shipdate >= ? AND l.l_shipdate < ? AND p.p_partkey IS NULL",
        Q14_PARAMS).fetchone()[0]
    pk_fk_admitted = (unique_parts[0] == unique_parts[1] and unmatched == 0)

    ours = []
    theirs = []
    duck_rows = None
    problems = []
    answer_checked = True
    if not pk_fk_admitted:
        problems.append("Q14 join-elimination PK/FK admission failed")
        answer_checked = False
    flow_ready = None
    bench_single = None
    flow_total_ns = []
    join_promo_ns = []
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                flow_ready, flow_run = flow_once(args.flow_bench, args.flow)
                flows = flow_run.get("sums")
                flow_total = None
                if flow_run.get("exact") and flows and flows[0]:
                    flow_total = int(flows[0][0])
                bench_single = bench_once(args.bench, args.part, args.lineitem,
                                          args.capacity, promo=True)
                if bench_single.get("query") != "q14":
                    problems.append(
                        f"bench query {bench_single.get('query')!r} is not q14")
                    answer_checked = False
                if bench_single.get("mismatched_groups"):
                    problems.append("kernel groups do not match the plan reference")
                promo_got = parse_int(bench_single.get("kernel_answer"))
                if flow_total != expected_total:
                    problems.append(
                        f"flow total revenue atoms: ours {flow_total} vs "
                        f"duckdb {expected_total}")
                    answer_checked = False
                if promo_got != expected_promo:
                    problems.append(
                        f"join promo revenue atoms: ours {promo_got} vs "
                        f"duckdb {expected_promo}")
                    answer_checked = False
                flow_total_ns.append(flow_run["elapsed_ns"])
                join_promo_ns.append(bench_single["kernel_median_ns"])
                ours.append(flow_run["elapsed_ns"] +
                            bench_single["kernel_median_ns"])
            else:
                elapsed, duck_rows = duckdb_once(con, Q14_SQL, Q14_PARAMS)
                theirs.append(elapsed)
                check = (int(Decimal(str(duck_rows[0][0])) * 10000),
                         int(Decimal(str(duck_rows[0][1])) * 10000))
                if check != (expected_promo, expected_total):
                    problems.append(f"DuckDB Q14 answer changed: {check}")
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
    bench_config = bench_single or {}
    flow_config = flow_ready or {}
    report = {
        "schema": 1,
        "tool": "compare_q14",
        "query": "q14",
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
            "date_bounds_days": Q14_PARAMS,
            "passes": ["flow-total", "promo-join"],
            "join_elimination_pk_fk": pk_fk_admitted,
            "flow_strategy": "vector",
            "flow_object_bytes": flow_config.get("object_bytes"),
            "memory_limit": args.memory_limit,
            "preserve_insertion_order": False,
            "llvm": "14",
            "opt_level": 3,
            "compact_sums": bench_config.get("compact_sums") == 1,
            "compact_counts": bench_config.get("compact_counts") == 1,
            "sorted_merge": bench_config.get("sorted_merge") == 1,
            "skip_mask": bench_config.get("skip_mask", 0),
            "match_mask": bench_config.get("match_mask", 0),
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
            "part": os.path.basename(args.part),
            "lineitem": os.path.basename(args.lineitem),
        },
        "aigen": {
            "arm": "kernel",
            "workload": bench_config.get("workload"),
            "hardware": bench_config.get("hardware"),
            "median_ns": ours_ns,
            "samples_ns": ours,
            "reference_median_ns": bench_config.get("reference_median_ns", 0),
            "groups": bench_config.get("groups", 0),
            "mismatched_groups": bench_config.get("mismatched_groups", 0),
            "object_bytes": bench_config.get("object_bytes"),
            "passes": {
                "flow-total": {"median_ns": median(flow_total_ns),
                               "samples_ns": flow_total_ns,
                               "answer": str(expected_total)},
                "promo-join": {"median_ns": median(join_promo_ns),
                               "samples_ns": join_promo_ns,
                               "answer": bench_config.get("kernel_answer")},
            },
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
        },
        "promo_revenue_atoms": expected_promo,
        "total_revenue_atoms": expected_total,
        "promo_revenue_percent": float(Decimal(expected_promo) * 100 / Decimal(expected_total)),
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb tables and our side loads its columnar files before timing",
            "part and lineitem inputs are sorted by partkey so the admitted sorted-merge join applies to both passes",
            "ai-gen applies admitted PK/FK join elimination for total revenue (flow scan on lineitem) and runs one PROMO-filtered sorted-merge join pass for promo revenue, summing both timed kernels; DuckDB executes one SQL query",
            "revenue atoms are extendedprice cents times discount complement percent (scale 10000), exact in integer/f64 range; both engine sums and the final percentage match DuckDB exact DECIMAL arithmetic",
        ],
    }
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({k: report[k] for k in
                      ("median_ns", "relative_mad", "aigen_over_duckdb",
                       "eligible", "measurement_status",
                       "promo_revenue_atoms", "total_revenue_atoms")}))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
