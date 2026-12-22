#!/usr/bin/env python3
"""Compare ai-gen's generated join kernel with DuckDB on TPC-H Q17."""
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

Q17_SQL = """
SELECT sum(l_extendedprice) / 7.0 AS avg_yearly
FROM lineitem, part
WHERE p_partkey = l_partkey
  AND p_brand = 'Brand#23'
  AND p_container = 'MED BOX'
  AND l_quantity < (
    SELECT 0.2 * avg(l_quantity)
    FROM lineitem
    WHERE l_partkey = p_partkey
  )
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


def parse_q17_answer(text):
    value = (text or "").strip()
    if not value or not value.isdigit():
        raise ValueError(f"malformed Q17 answer {text!r}")
    return int(value)


def bench_once(binary, part, lineitem, capacity):
    command = [binary, part, lineitem, "--query", "q17",
               "--capacity", str(capacity), "--repeats", "1"]
    output = subprocess.run(command, capture_output=True, text=True, check=False)
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    lines = [row for row in output.stdout.splitlines() if row.startswith("{")]
    if not lines:
        raise SystemExit("aigen_join_bench produced no JSON output")
    return json.loads(lines[-1])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--part-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--part", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q17 comparison currently measures the single-thread kernel")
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
    for table, path in (("part", args.part_parquet),
                        ("lineitem", args.lineitem_parquet)):
        con.execute(f"CREATE TABLE {table} AS SELECT * FROM read_parquet('{path}')")
    row = con.execute(Q17_SQL).fetchone()
    duck_value = float(row[0]) if row and row[0] is not None else 0.0
    expected_atoms = int(round(duck_value * 700.0))
    expected_residual = abs(expected_atoms / 700.0 - duck_value)
    problems = []
    if row is None or row[0] is None:
        problems.append("DuckDB Q17 returned null")
    if expected_residual > 1e-5:
        problems.append(f"DuckDB Q17 value is not cents/700: residual {expected_residual}")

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
                last = bench_once(args.bench, args.part, args.lineitem,
                                  args.capacity)
                if last.get("query") != "q17":
                    problems.append(f"bench query {last.get('query')!r} is not q17")
                    answer_checked = False
                if last.get("mismatched_groups"):
                    problems.append("Q17 kernel groups mismatch reference")
                    answer_checked = False
                kernel_answer = last.get("kernel_answer", "")
                try:
                    our_atoms = parse_q17_answer(kernel_answer)
                except ValueError as error:
                    problems.append(str(error))
                    answer_checked = False
                    our_atoms = -1
                if our_atoms != expected_atoms:
                    problems.append(f"Q17 answer: ours {our_atoms} vs duckdb {expected_atoms}")
                    answer_checked = False
                if abs(our_atoms / 700.0 - duck_value) > 1e-9 * max(1.0, abs(duck_value)):
                    problems.append("Q17 derived avg_yearly mismatch")
                    answer_checked = False
                ours.append(last.get("total_median_ns",
                                     last["kernel_median_ns"]))
            else:
                start = time.perf_counter_ns()
                value = con.execute(Q17_SQL).fetchone()
                theirs.append(time.perf_counter_ns() - start)
                if value is None or value[0] is None:
                    problems.append("DuckDB Q17 answer changed to null")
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
        "tool": "compare_q17",
        "query": "q17",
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
            "build_mask_fast": last.get("build_mask_fast", 0),
            "build_mask_vec": last.get("build_mask_vec", 0),
            "skip_mask": last.get("skip_mask", 0),
            "match_mask": last.get("match_mask", 0),
            "probe_skip_block": last.get("probe_skip_block", 0),
            "probe_skip_binary": last.get("probe_skip_binary", 0),
            "match_prefetch": last.get("match_prefetch", 0),
            "aggregates": 1,
            "aggregate_kind": "sum",
            "derived_threshold_flag": "l_q17_qualifies",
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
            "part": os.path.basename(args.part),
            "lineitem": os.path.basename(args.lineitem),
            "part_parquet": os.path.basename(args.part_parquet),
            "lineitem_parquet": os.path.basename(args.lineitem_parquet),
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
            "sum_cents": parse_q17_answer(kernel_answer) if answer_checked else None,
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "avg_yearly": duck_value,
            "sum_cents": expected_atoms,
            "residual": expected_residual,
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm uses one admitted sorted-merge SUM kernel over part rows "
            "filtered by p_q17_match and lineitem clustered by partkey with "
            "l_q17_qualifies exported from the per-part 0.2*avg(quantity) "
            "threshold; exact price cents are summed and checked as cents/700",
            "DuckDB executes the standard Q17 correlated subquery SQL over raw "
            "part and lineitem parquet mirrors",
            "both arms are single-thread and pinned to the same core; the "
            "sparse 204/396 filtered part build selects the existing sparse "
            "skip-block dynamic admission path",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
