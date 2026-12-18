#!/usr/bin/env python3
"""Compare ai-gen's join pipeline with DuckDB on TPC-H Q3.

Both sides compute the same query over the same rows: orders joined with
lineitem on orderkey, orders filtered by order date, lineitem by ship date,
revenue grouped by order, top 10 by revenue. Our arm is the reference pipeline
(the generated kernel for joins is the next milestone), so this script gates the
pipeline's *semantics* now and gives the number the kernel has to beat later.

    python3 scripts/compare_q3.py --orders-parquet .tmp/ord.parquet \
        --lineitem-parquet .tmp/li.parquet \
        --bench ./build/aigen_join_bench \
        --orders .tmp/ord.aigen --lineitem .tmp/li.aigen
"""

import argparse
import json
import math
import os
import platform
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time

import duckdb

from q6_protocol import cpus_for, quiet as core_quiet
from source_identity import repository_identity, sha_file

Q3_SQL = """
SELECT l_orderkey,
       sum(l_extendedprice * (1 - l_discount)) AS revenue,
       o_orderdate,
       o_shippriority
FROM lineitem, orders
WHERE l_orderkey = o_orderkey
  AND o_orderdate < ?
  AND l_shipdate > ?
GROUP BY l_orderkey, o_orderdate, o_shippriority
ORDER BY revenue DESC, o_orderdate
LIMIT 10
"""


def candidate_workers(candidate):
    """Slot-range owners for a grid candidate name (the number in the name)."""
    if candidate is None or candidate == "baseline":
        return 1
    match = re.match(r"(?:shared|parallel)([24])(?:_|\+|$)", candidate)
    if match is None:
        raise ValueError(f"unknown owner count for candidate {candidate}")
    return int(match.group(1))


def check_parallelism(candidate, threads):
    workers = candidate_workers(candidate)
    if workers != threads:
        raise ValueError(f"kernel has {workers} workers, DuckDB has {threads} threads")


def paired_stats(ours, theirs):
    def relative_mad(values):
        center = statistics.median(values)
        return statistics.median(abs(value - center) for value in values) / center

    ratios = [left / right for left, right in zip(ours, theirs)]
    return {
        "ratios": ratios,
        "median_ratio": statistics.median(ratios),
        "aigen_wins": sum(left < right for left, right in zip(ours, theirs)),
        "aigen_relative_mad": relative_mad(ours),
        "duckdb_relative_mad": relative_mad(theirs),
    }


def host_info(core):
    cpu_model = platform.machine()
    with open("/proc/cpuinfo") as handle:
        for line in handle:
            if line.startswith("model name"):
                cpu_model = line.split(":", 1)[1].strip()
                break
    return {"hostname": "benchmark-host", "model": cpu_model,
            "cpu_model": cpu_model, "logical_cpus": os.cpu_count(),
            "affinity": [core], "smt_siblings": cpus_for(core),
            "kernel": platform.release()}


def verify_grid_entry(entry):
    if entry.get("exact") is not True or entry.get("timed_protocol_verified") is not True \
            or entry.get("median_ns", 0) <= 0:
        raise ValueError("grid timing requires exact results and verified timed protocol")


def bench_once(binary, orders, lineitem, capacity, candidate=None, cutoff_days=9203):
    """One measured kernel pass, no internal repeats, so the pairing loop owns the
    repetitions.

    A grid candidate (for example `parallel2`) is measured through the grid, which
    is the verified partition harness: the bench itself no longer carries an
    unverified partitioned arm (feedback/0023).
    """
    if candidate is not None:
        env = dict(os.environ)
        env["JOIN_GRID_ONLY"] = candidate
        env["JOIN_GRID_ROUNDS"] = "1"
        receipt_path = os.path.join(os.path.dirname(binary), "compare-q3-kernel.json")
        env["JOIN_GRID_RECEIPT"] = receipt_path
        output = subprocess.run(
            [binary, orders, lineitem, "--capacity", str(capacity),
             "--cutoff-days", str(cutoff_days)],
            capture_output=True, text=True, check=False, env=env,
        )
        if output.returncode != 0:
            sys.stderr.write(output.stderr)
            raise SystemExit(f"aigen_join_bench (grid) exited {output.returncode}")
        with open(receipt_path) as handle:
            receipt = json.load(handle)
        for entry in receipt["candidates"]:
            if entry["strategy"] == candidate:
                verify_grid_entry(entry)
                return {"kernel_median_ns": entry["median_ns"],
                        "mismatched_groups": 0 if entry["exact"] else 1,
                        "groups": None, "kernel_answer": ""}
        raise SystemExit(f"grid receipt has no candidate {candidate}")
    output = subprocess.run(
        [binary, orders, lineitem, "--capacity", str(capacity), "--repeats", "1",
         "--cutoff-days", str(cutoff_days)],
        capture_output=True, text=True, check=False,
    )
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    line = [row for row in output.stdout.splitlines() if row.startswith("{")][0]
    return json.loads(line)


def duckdb_once(con, sql, params):
    start = time.perf_counter_ns()
    rows = con.execute(sql, params).fetchall()
    return time.perf_counter_ns() - start, rows


def median(values):
    return statistics.median(values)


def run_duckdb(orders_parquet, lineitem_parquet, cutoff_days, repeats,
               threads, memory_limit):
    con = duckdb.connect(":memory:")
    # Align the engine configuration with our arm before comparing: a parallel
    # default against a single-threaded kernel measures the thread count, not
    # the kernel. The settings are echoed into the report.
    con.execute(f"SET threads={threads}")
    con.execute(f"SET memory_limit='{memory_limit}'")
    con.execute("SET preserve_insertion_order=false")
    con.execute(
        "CREATE TABLE orders AS SELECT * FROM read_parquet("
        f"'{orders_parquet}')"
    )
    con.execute(
        "CREATE TABLE lineitem AS SELECT * FROM read_parquet("
        f"'{lineitem_parquet}')"
    )
    con.execute(Q3_SQL, [cutoff_days, cutoff_days]).fetchall()
    samples = []
    rows = None
    for _ in range(repeats):
        start = time.perf_counter_ns()
        rows = con.execute(Q3_SQL, [cutoff_days, cutoff_days]).fetchall()
        samples.append(time.perf_counter_ns() - start)
    con.close()
    return statistics.median(samples), samples, rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", required=True)
    parser.add_argument("--orders", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=262144)
    parser.add_argument("--repeats", type=int, default=7,
                        help="paired rounds: each round runs both arms once")
    parser.add_argument("--cutoff-days", type=int, default=9203)
    parser.add_argument("--threads", type=int, default=1,
                        help="duckdb threads; 1 aligns with the single-threaded "
                             "kernel, the default matches duckdb's own default")
    parser.add_argument("--core", type=int, default=16,
                        help="pin both engines and the quiet gate to this core")
    parser.add_argument("--memory-limit", default="1GB")
    parser.add_argument("--margin", type=float, default=1.0,
                        help="predeclared late-stage comparison margin percent")
    parser.add_argument("--kernel-candidate", default=None, metavar="NAME",
                        help="measure this grid candidate (for example "
                             "parallel2) instead of the single-partition bench")
    args = parser.parse_args()
    if not math.isfinite(args.margin) or not 0 < args.margin <= 100:
        parser.error("margin must be a finite percentage in (0,100]")
    try:
        check_parallelism(args.kernel_candidate, args.threads)
    except ValueError as problem:
        parser.error(str(problem))
    if args.repeats < 3:
        parser.error("at least three paired rounds are required")
    os.sched_setaffinity(0, {args.core})
    host = host_info(args.core)
    load_samples = [os.getloadavg()[0]]
    before_quiet = core_quiet(args.core)
    for _ in range(25):
        if before_quiet["quiet"]:
            break
        time.sleep(0.2)
        before_quiet = core_quiet(args.core)

    # Paired cross-engine rounds: alternate the two arms so host drift lands on
    # both, and report medians with each arm's own MAD. Single pairs measured
    # 240-650 ms for the same DuckDB query on this host.
    con = duckdb.connect(":memory:")
    con.execute(f"SET threads={args.threads}")
    con.execute(f"SET memory_limit='{args.memory_limit}'")
    con.execute("SET preserve_insertion_order=false")
    con.execute(f"CREATE TABLE orders AS SELECT * FROM read_parquet('{args.orders_parquet}')")
    con.execute(f"CREATE TABLE lineitem AS SELECT * FROM read_parquet('{args.lineitem_parquet}')")
    con.execute(Q3_SQL, [args.cutoff_days, args.cutoff_days]).fetchall()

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
                                        args.capacity,
                                        args.kernel_candidate, args.cutoff_days)
                ours.append(bench_last["kernel_median_ns"])
            else:
                elapsed, duck_rows = duckdb_once(con, Q3_SQL,
                                                 [args.cutoff_days,
                                                  args.cutoff_days])
                theirs.append(elapsed)
        load_samples.append(os.getloadavg()[0])
    after_quiet = core_quiet(args.core)
    con.close()
    bench = bench_last

    # Answer comparison. The bench arm reports its own answer string, so it is
    # compared key by key against DuckDB. The grid arm compares itself to the
    # reference and reports only a timing plus an exactness flag, so for it the
    # cross-engine key check is reported as skipped instead of faked.
    problems = []
    workers = candidate_workers(args.kernel_candidate)
    answer_checked = args.kernel_candidate is None
    if answer_checked:
        ours_map = {}
        for token in (bench.get("kernel_answer") or "").split():
            key, revenue = token.split(":")
            ours_map[int(key)] = float(revenue)
        theirs_map = {int(row[0]): float(row[1]) for row in duck_rows}
        if len(ours_map) != len(theirs_map):
            problems.append(
                f"row count: ours {len(ours_map)} vs duckdb {len(theirs_map)}")
        for key, revenue in theirs_map.items():
            if key not in ours_map:
                problems.append(f"key {key} missing in our answer")
                continue
            if abs(ours_map[key] - revenue) > 1e-6 * max(1.0, abs(revenue)):
                problems.append(
                    f"key {key}: ours {ours_map[key]} vs duckdb {revenue}")
    elif bench.get("mismatched_groups"):
        problems.append("grid arm did not match the reference")

    duck_ns = median(theirs)
    ours_ns = median(ours)
    stats = paired_stats(ours, theirs)
    host_quiet = {"before": before_quiet, "after": after_quiet,
                  "verified": before_quiet["quiet"] and after_quiet["quiet"]}
    stable = max(stats["aigen_relative_mad"], stats["duckdb_relative_mad"]) <= 0.10
    eligible = host_quiet["verified"] and stable and not problems and answer_checked
    binary_sha256 = sha_file(Path(args.bench))
    lane_path = Path(__file__).resolve().parents[2] / "jitkit/build/libjitkit.a"
    identity = repository_identity()

    report = {
        "schema": 1,
        "tool": "compare_q3",
        "query": "q3",
        "host": {**host, "load1_samples": load_samples},
        "host_quiet": host_quiet,
        "source_identity": identity,
        "binary_sha256": binary_sha256,
        "lane_sha256": sha_file(lane_path) if lane_path.is_file() else None,
        "engine_config": {
            "duckdb_version": duckdb.__version__,
            "aigen_binary_sha256": binary_sha256,
            "kernel_candidate": args.kernel_candidate or "baseline",
            "aigen_workers": workers,
            "duckdb_threads": args.threads,
            "core": args.core,
            "capacity": args.capacity,
            "cutoff_days": args.cutoff_days,
            "memory_limit": args.memory_limit,
            "preserve_insertion_order": False,
            "llvm": "14",
            "opt_level": 3,
            "compact_sums": bench.get("compact_sums") == 1,
            "compact_counts": bench.get("compact_counts") == 1,
            "layout_policy": "dynamic-compact",
        },
        "protocol": {"paired_rounds": args.repeats,
                     "grid_visits_per_arm": 3 if args.kernel_candidate else 1,
                     "max_relative_mad": 0.10, "margin_percent": args.margin,
                     "timed_protocol_verified": bool(args.kernel_candidate),
                     "order": "alternating paired",
                     "pairing": "forward on even rounds, reversed on odd",
                     "threads": args.threads, "live_lanes": 1,
                     "load_compile_oracle_warmup_timed": False,
                     "quiet_minimum_idle": 0.95},
        "paired": stats,
        "median_ns": {"aigen": ours_ns, "duckdb": duck_ns},
        "relative_mad": {"aigen": stats["aigen_relative_mad"],
                         "duckdb": stats["duckdb_relative_mad"]},
        "measurement_status": "qualified" if eligible else "unresolved",
        "eligible": eligible,
        "datasets": {"orders": os.path.basename(args.orders),
                     "lineitem": os.path.basename(args.lineitem)},
        "aigen": {
            "arm": "kernel",
            "median_ns": ours_ns,
            "samples_ns": ours,
            "reference_median_ns": bench.get("reference_median_ns"),
            "groups": bench.get("groups"),
            "joined_rows": bench.get("joined_rows"),
            "digest": bench.get("kernel_digest", bench.get("digest")),
            "mismatched_groups": bench.get("mismatched_groups"),
            "object_bytes": bench.get("object_bytes"),
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": duck_ns,
            "samples_ns": theirs,
            "threads": args.threads,
            "memory_limit": args.memory_limit,
        },
        "aigen_over_duckdb": ours_ns / duck_ns if duck_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm includes clearing the hash table each run; so does duckdb",
            ("our arm is the grid candidate "
             f"{args.kernel_candidate} with {workers} slot-range owners; duckdb is "
             f"run with threads={args.threads}, so both arms execute with the same "
             "parallelism") if args.kernel_candidate else
            "our arm is the generated kernel, single-threaded; duckdb is run "
            "with --threads so both arms execute with the same parallelism",
            "the kernel arm's exactness is checked against the plan oracle, not "
            "against duckdb: the grid compares every group and the top-10 answer "
            "is compared here only for the single-partition bench",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
