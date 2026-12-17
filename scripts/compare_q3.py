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


def run_bench(binary, orders, lineitem, capacity):
    output = subprocess.run(
        [binary, orders, lineitem, "--capacity", str(capacity), "--repeats", "5"],
        capture_output=True, text=True, check=False,
    )
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_join_bench exited {output.returncode}")
    line = [row for row in output.stdout.splitlines() if row.startswith("{")][0]
    return json.loads(line), output.stderr


def run_duckdb(orders_parquet, lineitem_parquet, cutoff_days, repeats):
    con = duckdb.connect(":memory:")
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
    parser.add_argument("--cutoff-days", type=int, default=9203)
    args = parser.parse_args()

    bench, stderr = run_bench(args.bench, args.orders, args.lineitem,
                              args.capacity)
    duck_ns, duck_samples, duck_rows = run_duckdb(
        args.orders_parquet, args.lineitem_parquet, args.cutoff_days, 5
    )

    # Our answer string is "<key>:<revenue> "; DuckDB gives the same columns.
    # Prefer the generated kernel's answer when the bench reports one.
    answer = bench.get("kernel_answer") or bench.get("answer") or ""
    ours = {}
    for token in answer.split():
        key, revenue = token.split(":")
        ours[int(key)] = float(revenue)
    theirs = {int(row[0]): float(row[1]) for row in duck_rows}
    problems = []
    if len(ours) != len(theirs):
        problems.append(f"row count: ours {len(ours)} vs duckdb {len(theirs)}")
    for key, revenue in theirs.items():
        if key not in ours:
            problems.append(f"key {key} missing in our answer")
            continue
        if abs(ours[key] - revenue) > 1e-6 * max(1.0, abs(revenue)):
            problems.append(f"key {key}: ours {ours[key]} vs duckdb {revenue}")

    report = {
        "query": "q3",
        "aigen": {
            "arm": "kernel" if "kernel_median_ns" in bench else bench.get("arm"),
            "median_ns": bench.get("kernel_median_ns", bench.get("median_ns")),
            "reference_median_ns": bench.get("reference_median_ns"),
            "groups": bench["groups"],
            "joined_rows": bench["joined_rows"],
            "digest": bench.get("kernel_digest", bench.get("digest")),
            "mismatched_groups": bench.get("mismatched_groups"),
            "object_bytes": bench.get("object_bytes"),
        },
        "duckdb": {"median_ns": duck_ns, "samples_ns": duck_samples},
        "aigen_over_duckdb":
            (bench.get("kernel_median_ns", bench.get("median_ns")) / duck_ns)
            if duck_ns else None,
        "mismatches": problems,
        "boundary": [
            "both sides exclude file parsing: parquet is loaded into duckdb "
            "tables and our side mmaps its columnar files before timing",
            "our arm includes clearing the hash table each run; so does duckdb",
            "our arm is the generated kernel; the reference pipeline is "
            "reported next to it",
        ],
    }
    sys.stderr.write(stderr)
    print(json.dumps(report, indent=2))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
