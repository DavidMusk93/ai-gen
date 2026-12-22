#!/usr/bin/env python3
"""Compare ai-gen's generated Q20 kernel with DuckDB standard Q20 SQL."""
import argparse
import hashlib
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


def parse_q20_answer(text):
    value = (text or "").strip()
    if not value:
        return ()
    rows = []
    for token in value.split():
        parts = token.split(":")
        if len(parts) != 2 or any(not part.isdigit() for part in parts):
            raise ValueError(f"malformed Q20 answer {text!r}")
        rows.append(tuple(int(part) for part in parts))
    return tuple(rows)


def canonical_answer(rows):
    return "\n".join(f"{name_rank}:{addr_rank}"
                     for name_rank, addr_rank in rows)


def answer_sha256(rows):
    return hashlib.sha256(canonical_answer(rows).encode()).hexdigest()


def supplier_rank_map(con):
    rows = con.execute(
        "SELECT s_suppkey, s_name, s_address, "
        "CAST(ROW_NUMBER() OVER (ORDER BY s_name) - 1 AS INTEGER), "
        "CAST(ROW_NUMBER() OVER (ORDER BY s_address, s_suppkey) - 1 AS INTEGER) "
        "FROM supplier").fetchall()
    result = {}
    for key, name, address, name_rank, addr_rank in rows:
        result[str(name)] = (int(key), str(address), int(name_rank),
                             int(addr_rank))
    return result


def expected_rows(con, ranks):
    rows = con.execute(Q20_SQL).fetchall()
    expected = []
    for name, address in rows:
        entry = ranks[str(name)]
        if entry[1] != str(address):
            raise ValueError(
                f"Q20 supplier {name!r} address changed from raw supplier row")
        expected.append((entry[2], entry[3]))
    return tuple(expected)


def mismatch_summary(actual, expected):
    if len(actual) != len(expected):
        return f"length ours={len(actual)} duckdb={len(expected)}"
    for index, (left, right) in enumerate(zip(actual, expected)):
        if left != right:
            return f"first diff at {index}: ours={left} duckdb={right}"
    return "ordered answers differ"


def bench_once(binary, build, probe, capacity):
    command = [binary, build, probe, "--query", "q20",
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
    parser.add_argument("--supplier-parquet", required=True)
    parser.add_argument("--nation-parquet", required=True)
    parser.add_argument("--partsupp-parquet", required=True)
    parser.add_argument("--lineitem-parquet", required=True)
    parser.add_argument("--bench", default="./build/aigen_join_bench")
    parser.add_argument("--build", required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--capacity", type=int, default=1 << 20)
    parser.add_argument("--repeats", type=int, default=11)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--memory-limit", default="4GB")
    parser.add_argument("--margin", type=float, default=1.0)
    args = parser.parse_args()
    if args.threads != 1:
        parser.error("TPC-H Q20 comparison currently measures the single-thread kernel")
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
            ("part", args.part_parquet),
            ("supplier", args.supplier_parquet),
            ("nation", args.nation_parquet),
            ("partsupp", args.partsupp_parquet),
            ("lineitem", args.lineitem_parquet)):
        con.execute(f"CREATE TABLE {table} AS SELECT * FROM read_parquet('{path}')")
    ranks = supplier_rank_map(con)
    expected = expected_rows(con, ranks)
    expected_sha = answer_sha256(expected)
    problems = []
    if not expected:
        problems.append("DuckDB Q20 returned no rows")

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
                last = bench_once(args.bench, args.build, args.probe,
                                  args.capacity)
                if last.get("query") != "q20":
                    problems.append(f"bench query {last.get('query')!r} is not q20")
                    answer_checked = False
                if last.get("mismatched_groups"):
                    problems.append("Q20 kernel groups mismatch reference")
                    answer_checked = False
                kernel_answer = last.get("kernel_answer", "")
                try:
                    actual = parse_q20_answer(kernel_answer)
                except ValueError as error:
                    problems.append(str(error))
                    actual = ()
                    answer_checked = False
                if actual != expected:
                    problems.append(
                        "Q20 answer mismatch: " + mismatch_summary(actual, expected))
                    answer_checked = False
                ours.append(last.get("total_median_ns",
                                     last["kernel_median_ns"]))
            else:
                start = time.perf_counter_ns()
                check = expected_rows(con, ranks)
                theirs.append(time.perf_counter_ns() - start)
                if check != expected:
                    problems.append("DuckDB Q20 answer changed")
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
        "tool": "compare_q20",
        "query": "q20",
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
            "carried_columns": 2,
            "aggregates": 1,
            "derived_group_key": "g_q20_key",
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
            "build": os.path.basename(args.build),
            "probe": os.path.basename(args.probe),
            "part_parquet": os.path.basename(args.part_parquet),
            "supplier_parquet": os.path.basename(args.supplier_parquet),
            "nation_parquet": os.path.basename(args.nation_parquet),
            "partsupp_parquet": os.path.basename(args.partsupp_parquet),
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
            "answer_rows": len(expected),
            "answer_sha256": expected_sha,
            "rows": [
                {"name_rank": name_rank, "addr_rank": addr_rank}
                for name_rank, addr_rank in expected
            ],
        },
        "duckdb": {
            "version": duckdb.__version__,
            "median_ns": theirs_ns,
            "samples_ns": theirs,
            "threads": 1,
            "memory_limit": args.memory_limit,
            "answer_rows": len(expected),
            "answer_sha256": expected_sha,
            "rows": [
                {"name_rank": name_rank, "addr_rank": addr_rank}
                for name_rank, addr_rank in expected
            ],
        },
        "aigen_over_duckdb": ours_ns / theirs_ns if theirs_ns else None,
        "mismatches": problems,
        "answer_checked_against_duckdb": answer_checked,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm joins Canadian supplier build keys carrying lexicographic "
            "name and address ranks to pre-closed distinct qualifying supplier "
            "keys and counts rows with the generic COUNT aggregate; the "
            "formatter emits name-rank:address-rank ordered by name rank",
            "DuckDB executes the standard Q20 nested IN and 0.5*SUM threshold "
            "SQL over raw part, supplier, nation, partsupp and lineitem "
            "parquet mirrors",
            "both arms are single-thread and pinned to the same core; our arm "
            "times the generated sorted-merge COUNT kernel while DuckDB times SQL execution",
        ],
    }

    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
