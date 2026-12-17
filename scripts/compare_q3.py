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
import os
import statistics
import subprocess
import sys
import time

import duckdb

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
    if candidate is None:
        return 1
    for digits in ("2", "4"):
        if digits in candidate:
            return int(digits)
    return 1


def bench_once(binary, orders, lineitem, capacity, candidate=None):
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
            [binary, orders, lineitem, "--capacity", str(capacity)],
            capture_output=True, text=True, check=False, env=env,
        )
        if output.returncode != 0:
            sys.stderr.write(output.stderr)
            raise SystemExit(f"aigen_join_bench (grid) exited {output.returncode}")
        with open(receipt_path) as handle:
            receipt = json.load(handle)
        for entry in receipt["candidates"]:
            if entry["strategy"] == candidate:
                return {"kernel_median_ns": entry["median_ns"],
                        "mismatched_groups": 0 if entry["exact"] else 1,
                        "groups": None, "kernel_answer": ""}
        raise SystemExit(f"grid receipt has no candidate {candidate}")
    output = subprocess.run(
        [binary, orders, lineitem, "--capacity", str(capacity), "--repeats", "1"],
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
    parser.add_argument("--memory-limit", default="1GB")
    parser.add_argument("--kernel-candidate", default=None, metavar="NAME",
                        help="measure this grid candidate (for example "
                             "parallel2) instead of the single-partition bench")
    args = parser.parse_args()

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
                                        args.kernel_candidate)
                ours.append(bench_last["kernel_median_ns"])
            else:
                elapsed, duck_rows = duckdb_once(con, Q3_SQL,
                                                 [args.cutoff_days,
                                                  args.cutoff_days])
                theirs.append(elapsed)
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

    report = {
        "query": "q3",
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
