#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q15.

Both sides compute the same query over the same rows: the lineitem revenue
view for 1996-01-01..1996-04-01 grouped by supplier, joined to supplier, and
the maximum-revenue supplier selected by s_suppkey. The kernel groups by
suppkey with exact scale-10000 revenue atoms; the script folds those groups to
the winning (suppkey, atom) pair and checks it against DuckDB's exact DECIMAL
query, including the supplier attributes determined by the winning key.

    python3 scripts/compare_q15.py \
        --supplier-parquet .tmp/q15_supplier_sf1.parquet \
        --lineitem-parquet .tmp/q15_li_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --supplier .tmp/q15_supplier_sf1.aigen \
        --lineitem .tmp/q15_li_sf1.aigen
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

Q15_SQL = """
WITH revenue0(supplier_no, total_revenue) AS (
  SELECT l_suppkey,
         sum(CAST(l_extendedprice AS DECIMAL(15,2)) *
             (CAST(1 AS DECIMAL(4,2)) - CAST(l_discount AS DECIMAL(4,2))))
  FROM lineitem
  WHERE l_shipdate >= ? AND l_shipdate < ?
  GROUP BY l_suppkey
)
SELECT s_suppkey, s_name, s_address, s_phone, total_revenue
FROM supplier, revenue0
WHERE s_suppkey = supplier_no
  AND total_revenue = (SELECT max(total_revenue) FROM revenue0)
ORDER BY s_suppkey
"""

# TPC-H Q15 fixed range: l_shipdate in [1996-01-01, 1996-04-01), encoded as
# days since 1970-01-01 matching export_tpch.py.
Q15_PARAMS = [9496, 9587]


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


def parse_q15_answer(text):
    token = (text or "").strip()
    parts = token.split(":")
    if len(parts) != 2:
        raise ValueError(f"malformed Q15 answer {text!r}")
    return int(parts[0]), int(parts[1])


def duckdb_atoms(value):
    return int(Decimal(str(value)) * 10000)


def bench_once(binary, supplier, lineitem, capacity):
    command = [binary, supplier, lineitem, "--query", "q15",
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
    parser.add_argument("--supplier-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--supplier", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q15 comparison currently measures the single-thread kernel")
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
        f"CREATE TABLE supplier AS SELECT * FROM "
        f"read_parquet('{args.supplier_parquet}')")
    con.execute(
        f"CREATE TABLE lineitem AS SELECT * FROM "
        f"read_parquet('{args.lineitem_parquet}')")
    con.execute(Q15_SQL, Q15_PARAMS).fetchall()

    ours = []
    theirs = []
    duck_rows = None
    bench_last = None
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                bench_last = bench_once(args.bench, args.supplier, args.lineitem,
                                        args.capacity)
                ours.append(bench_last.get("total_median_ns",
                                           bench_last["kernel_median_ns"]))
            else:
                elapsed, duck_rows = duckdb_once(con, Q15_SQL, Q15_PARAMS)
                theirs.append(elapsed)
        load_samples.append(os.getloadavg()[0])
    after_quiet = quiet_for(cores)
    con.close()
    bench = bench_last

    problems = []
    if bench.get("query") != "q15":
        problems.append(f"bench query {bench.get('query')!r} is not q15")
    if bench.get("mismatched_groups"):
        problems.append("kernel groups do not match the plan reference")
    kernel_answer = bench.get("kernel_answer") or ""
    answer_checked = bool(kernel_answer.strip())
    winner_key = None
    winner_atoms = None
    winner_rows = len(duck_rows or [])
    duck_winners = None
    if answer_checked:
        try:
            our_key, our_atoms = parse_q15_answer(kernel_answer)
        except ValueError as error:
            problems.append(str(error))
            answer_checked = False
        else:
            if not duck_rows:
                problems.append("DuckDB Q15 returned no winning supplier")
                answer_checked = False
            else:
                duck_winners = [
                    (int(row[0]), duckdb_atoms(row[4]), row)
                    for row in duck_rows
                ]
                winner_key = duck_winners[0][0]
                winner_atoms = max(item[1] for item in duck_winners)
                if any(item[1] != winner_atoms for item in duck_winners):
                    problems.append("DuckDB Q15 winner rows disagree on revenue")
                if our_key != winner_key or our_atoms != winner_atoms:
                    problems.append(
                        f"winner: ours {our_key}:{our_atoms} vs duckdb "
                        f"{winner_key}:{winner_atoms}")
                if len(duck_winners) > 1 and our_key != min(
                        item[0] for item in duck_winners):
                    problems.append("winner key tie-break is not minimum suppkey")
    else:
        problems.append("bench did not provide a Q15 winner answer")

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
        "tool": "compare_q15",
        "query": "q15",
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
            "date_bounds_days": Q15_PARAMS,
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
            "supplier": os.path.basename(args.supplier),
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
            "answer": {
                "s_suppkey": winner_key,
                "total_revenue_atoms": winner_atoms,
                "winner_rows": winner_rows,
                "tie_suppkeys": [item[0] for item in (duck_winners or [])],
                "winner_attributes": (
                    {"s_name": duck_winners[0][2][1],
                     "s_address": duck_winners[0][2][2],
                     "s_phone": duck_winners[0][2][3]}
                    if duck_winners else None),
            },
        },
        "winner_supplier_key": winner_key,
        "winner_rows": winner_rows,
        "total_revenue_atoms": winner_atoms,
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm executes the complete TPC-H Q15 lineitem revenue view "
            "(shipdate range and per-supplier exact revenue atoms) through the "
            "admitted sorted-merge supplier/lineitem join and folds the groups "
            "to the maximum-revenue supplier key; the winning supplier attributes "
            "are a primary-key projection checked from the same key",
            "DuckDB executes the standard Q15 CTE, max-revenue predicate, "
            "supplier join and s_suppkey ordering with exact DECIMAL arithmetic",
            "both arms are single-thread and pinned to the same core; our arm "
            "times the generated kernel with sorted-merge dense output, while "
            "DuckDB times SQL execution",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
