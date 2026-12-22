#!/usr/bin/env python3
"""Compare ai-gen's generated join kernels with DuckDB on TPC-H Q12.

Default single mode scans lineitem once via two 0/1 indicator SUMs and folds
per-order groups by carried priority into four exact counts. Pair mode keeps
the legacy MAIL/SHIP COUNT passes for paired diagnostics.

    python3 scripts/compare_q12.py \
        --orders-parquet .tmp/q12_orders_sf1.parquet \
        --lineitem-parquet .tmp/q12_li_sf1.parquet \
        --bench ./build/aigen_join_bench \
        --orders .tmp/q12_orders_sf1.aigen \
        --lineitem .tmp/q12_li_sf1.aigen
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
  AND o_orderdate < DATE '1995-01-01'
  AND l_receiptdate >= DATE '1994-01-01'
GROUP BY l_shipmode
ORDER BY l_shipmode
"""

Q12_PASSES = {1: "MAIL", 2: "SHIP"}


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


def parse_q12_answer(text):
    parts = (text or "").strip().split(":")
    if len(parts) != 2:
        raise ValueError(f"malformed Q12 answer {text!r}")
    return int(parts[0]), int(parts[1])


def parse_q12_single_answer(text):
    parts = [part for part in (text or "").strip().split(":") if part != ""]
    if len(parts) != 4:
        raise ValueError(f"malformed Q12 single answer {text!r}")
    values = tuple(int(part) for part in parts)
    return {"MAIL": (values[0], values[1]), "SHIP": (values[2], values[3])}


def bench_once(binary, orders, lineitem, capacity, pass_index):
    command = [binary, orders, lineitem, "--query", "q12",
               "--q12-pass", str(pass_index), "--capacity", str(capacity),
               "--repeats", "1"]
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
    parser.add_argument("--orders-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--orders", required=True)
    parser.add_argument("--lineitem", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 21)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="2GB")
    parser.add_argument("--margin", type=float, default=1.0)
    parser.add_argument("--q12-mode", choices=("single", "pair"), default="single")
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q12 comparison currently measures single-thread kernels")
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
    duck_rows = con.execute(Q12_SQL).fetchall()
    expected = {str(row[0]): (int(row[1]), int(row[2])) for row in duck_rows}
    problems = []
    if set(expected) != {"MAIL", "SHIP"}:
        problems.append(f"DuckDB Q12 shipmode groups: {sorted(expected)}")

    ours = []
    theirs = []
    single = args.q12_mode == "single"
    pass_samples = {0: []} if single else {1: [], 2: []}
    pass_answers = {}
    pass_configs = {}
    answer_checked = not problems
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                round_ns = 0
                pass_indices = (0,) if single else (1, 2)
                for pass_index in pass_indices:
                    result = bench_once(args.bench, args.orders, args.lineitem,
                                        args.capacity, pass_index)
                    if result.get("query") != "q12":
                        problems.append(f"bench query {result.get('query')!r} is not q12")
                        answer_checked = False
                    if result.get("mismatched_groups"):
                        problems.append(f"Q12 pass {pass_index} groups mismatch reference")
                        answer_checked = False
                    if single:
                        try:
                            answer = parse_q12_single_answer(result.get("kernel_answer"))
                        except ValueError as error:
                            problems.append(str(error))
                            answer_checked = False
                            answer = {"MAIL": (0, 0), "SHIP": (0, 0)}
                        pass_answers["SINGLE"] = result.get("kernel_answer", "")
                    else:
                        name = Q12_PASSES[pass_index]
                        try:
                            answer = parse_q12_answer(result.get("kernel_answer"))
                        except ValueError as error:
                            problems.append(f"{name}: {error}")
                            answer_checked = False
                            answer = (0, 0)
                        pass_answers[name] = "%d:%d" % answer
                        if expected.get(name) != answer:
                            problems.append(
                                f"{name}: ours {answer} vs duckdb {expected.get(name)}")
                            answer_checked = False
                    if single:
                        for name in ("MAIL", "SHIP"):
                            if expected.get(name) != answer.get(name):
                                problems.append(
                                    f"{name}: ours {answer.get(name)} vs duckdb {expected.get(name)}")
                                answer_checked = False
                    pass_samples[pass_index].append(result["kernel_median_ns"])
                    round_ns += result.get("total_median_ns",
                                           result["kernel_median_ns"])
                    pass_configs[pass_index] = result
                ours.append(round_ns)
            else:
                elapsed, rows = duckdb_once(con, Q12_SQL)
                theirs.append(elapsed)
                if len(rows) != 2:
                    problems.append(f"DuckDB Q12 rows changed: {len(rows)}")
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
    last_config = pass_configs.get(0 if single else 2, {})

    if single:
        passes_report = {
            "single": {
                "median_ns": median(pass_samples[0]),
                "samples_ns": pass_samples[0],
                "answer": pass_answers.get("SINGLE", ""),
                "groups": pass_configs.get(0, {}).get("groups", 0),
                "object_bytes": pass_configs.get(0, {}).get("object_bytes"),
            }
        }
        aigen_answer = pass_answers.get("SINGLE", "")
        engine_passes = ["single"]
        aggregates = 2
    else:
        passes_report = {
            Q12_PASSES[i]: {
                "median_ns": median(pass_samples[i]),
                "samples_ns": pass_samples[i],
                "answer": pass_answers.get(Q12_PASSES[i], "0:0"),
                "groups": pass_configs.get(i, {}).get("groups", 0),
                "object_bytes": pass_configs.get(i, {}).get("object_bytes"),
            }
            for i in (1, 2)
        }
        aigen_answer = " ".join(
            "%s:%s" % (name, pass_answers.get(name, "0:0")) for name in ("MAIL", "SHIP"))
        engine_passes = ["mail", "ship"]
        aggregates = 1

    report = {
        "schema": 1,
        "tool": "compare_q12",
        "query": "q12",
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
            "mode": args.q12_mode,
            "passes": engine_passes,
            "aggregates": aggregates,
            "memory_limit": args.memory_limit,
            "preserve_insertion_order": False,
            "llvm": "14",
            "opt_level": 3,
            "compact_sums": all(c.get("compact_sums") == 1 for c in pass_configs.values()),
            "compact_counts": all(c.get("compact_counts") == 1 for c in pass_configs.values()),
            "sorted_merge": all(c.get("sorted_merge") == 1 for c in pass_configs.values()),
            "build_mask": last_config.get("build_mask", 0),
            "build_mask_fast": last_config.get("build_mask_fast", 0),
            "build_mask_vec": last_config.get("build_mask_vec", 0),
            "skip_mask": last_config.get("skip_mask", 0),
            "match_mask": last_config.get("match_mask", 0),
            "probe_skip_block": last_config.get("probe_skip_block", 0),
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
            "median_ns": ours_ns,
            "workload": pass_configs.get(0 if single else 2, {}).get("workload"),
            "hardware": pass_configs.get(0 if single else 2, {}).get("hardware"),
            "samples_ns": ours,
            "passes": passes_report,
            "groups": sum(pass_configs.get(i, {}).get("groups", 0)
                          for i in ((0,) if single else (1, 2))),
            "mismatched_groups": sum(
                pass_configs.get(i, {}).get("mismatched_groups", 0)
                for i in ((0,) if single else (1, 2))),
            "object_bytes": sum(
                pass_configs.get(i, {}).get("object_bytes", 0) or 0
                for i in ((0,) if single else (1, 2))),
            "answer": aigen_answer,
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "answer": {
                name: {"high_line_count": pair[0], "low_line_count": pair[1]}
                for name, pair in sorted(expected.items())
            },
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "single mode scans lineitem once: the shipmode class probe selects "
            "MAIL/SHIP, two 0/1 indicator SUMs count each mode per order, and "
            "carried priority folds high/low totals; pair mode runs two legacy "
            "COUNT passes for diagnostics",
            "DuckDB executes the standard two-table Q12 SQL with explicit "
            "CASE sums ordered by l_shipmode",
            "both arms are single-thread and pinned to the same core; our arm "
            "times the generated kernels with sorted-merge output while "
            "DuckDB times SQL execution",
        ],
    }
    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
