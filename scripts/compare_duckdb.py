#!/usr/bin/env python3
"""Compare ai-gen's generated Q1 kernel with DuckDB on identical data.

The kernel reads ai-gen's mmap'd columnar file; DuckDB reads a Parquet export of
the same table into an in-memory table, and the timed statement is the query
only. Both sides therefore exclude file parsing from the timed region. DuckDB's
scan also decodes Parquet-encoded vectors once, at load time, so neither side
pays decompression inside the timed region.

    python3 scripts/compare_duckdb.py --aigen .tmp/tpch_sf01.aigen \
        --parquet .tmp/tpch_sf01.parquet --bench ./build/aigen_bench
"""

import argparse
import json
import statistics
import subprocess
import sys
import time

import duckdb

# Slot order matches aigen_plan in src/aigen_bench.c:
#   0 sum_qty, 1 sum_base_price, 2 sum_disc_price, 3 sum_charge,
#   4 sum_discount, 5 count, 6 avg_qty (as a sum), 7 avg_disc (as a sum)
Q1_SQL = """
SELECT l_returnflag, l_linestatus,
       sum(l_quantity) AS sum_qty,
       sum(l_extendedprice) AS sum_base_price,
       sum(l_extendedprice * (1 - l_discount)) AS sum_disc_price,
       sum(l_extendedprice * (1 - l_discount) * (1 + l_tax)) AS sum_charge,
       sum(l_discount) AS sum_disc,
       count(*) AS count_order,
       avg(l_quantity) AS avg_qty,
       avg(l_discount) AS avg_disc
FROM lineitem
WHERE l_shipdate <= CAST(? AS INTEGER)
GROUP BY l_returnflag, l_linestatus
ORDER BY l_returnflag, l_linestatus
"""

Q1_DATE_SQL = """
SELECT sum(l_quantity), sum(l_extendedprice),
       sum(l_extendedprice * (1 - l_discount)),
       sum(l_extendedprice * (1 - l_discount) * (1 + l_tax)),
       sum(l_discount), count(*)
FROM lineitem
WHERE l_shipdate >= ? AND l_shipdate < ?
"""

FLAGS = "ANR"
STATUSES = "FO"


def bench_once(binary, dataset, opt_level, plan, strategy):
    """One run, one measured pass: the pairing loop owns the repetitions."""
    output = subprocess.run(
        [binary, dataset, "1", "--opt", str(opt_level), "--plan", plan,
         "--strategy", strategy],
        capture_output=True, text=True, check=False,
    )
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"aigen_bench exited {output.returncode}")
    line = [row for row in output.stdout.splitlines() if row.startswith("{")][0]
    return json.loads(line)


def run_duckdb(parquet, cutoff_days, repeats, threads=1):
    con = duckdb.connect(":memory:")
    # Match the arm's parallelism before comparing; the setting is reported.
    con.execute(f"SET threads={threads}")
    con.execute("SET memory_limit='1GB'")
    con.execute(f"CREATE TABLE lineitem AS SELECT * FROM read_parquet('{parquet}')")
    con.execute(Q1_SQL, [cutoff_days]).fetchall()  # warm
    samples = []
    rows = None
    for _ in range(repeats):
        start = time.perf_counter_ns()
        rows = con.execute(Q1_SQL, [cutoff_days]).fetchall()
        samples.append(time.perf_counter_ns() - start)
    con.close()
    return statistics.median(samples), samples, rows


def run_duckdb_date(parquet, repeats, threads=1):
    """The q1_date pivot: a one-year ship-date window, six aggregates."""
    con = duckdb.connect(":memory:")
    con.execute(f"SET threads={threads}")
    con.execute("SET memory_limit='1GB'")
    con.execute(f"CREATE TABLE lineitem AS SELECT * FROM read_parquet('{parquet}')")
    con.execute(Q1_DATE_SQL, [8766, 9131]).fetchall()
    samples = []
    rows = None
    for _ in range(repeats):
        start = time.perf_counter_ns()
        rows = con.execute(Q1_DATE_SQL, [8766, 9131]).fetchall()
        samples.append(time.perf_counter_ns() - start)
    con.close()
    return statistics.median(samples), samples, rows


def duckdb_slots(rows):
    """DuckDB rows -> {group index: [slot values]} in the kernel's order."""
    out = {}
    for flag, status, sq, sbp, sdp, sch, sdis, cnt, avgq, avgd in rows:
        group = FLAGS.index(flag) + len(FLAGS) * STATUSES.index(status)
        out[group] = [
            sq, sbp, sdp, sch, sdis, cnt, avgq * cnt, avgd * cnt,
        ]
    return out


def compare(bench, duck):
    problems = []
    if bench["group_count"] != len(duck):
        problems.append(
            f"group count: kernel {bench['group_count']} vs duckdb {len(duck)}"
        )
    for row in bench["groups"]:
        group = row["group"]
        if group not in duck:
            problems.append(f"group {group} missing in duckdb")
            continue
        expected = duck[group]
        if int(expected[5]) != int(row["count"]):
            problems.append(
                f"group {group} count: kernel {row['count']} vs duckdb {int(expected[5])}"
            )
        kernel_slots = min(len(row["sums"]), bench["aggregates"])
        for slot in range(min(len(expected), kernel_slots)):
            # Slot 5 is COUNT: the kernel keeps it in counts[], not in sums[].
            a = float(row["count"]) if slot == 5 else float(row["sums"][slot])
            b = float(expected[slot])
            scale = max(abs(a), abs(b), 1e-9)
            if abs(a - b) > 1e-9 * scale:
                problems.append(
                    f"group {group} slot {slot}: kernel {a!r} vs duckdb {b!r}"
                )
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--aigen", required=True)
    parser.add_argument("--parquet", required=True)
    parser.add_argument("--bench", required=True)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--opt", type=int, default=3)
    parser.add_argument("--query", default="q1", choices=["q1", "q1_date"])
    parser.add_argument("--plan", default="q1_noavg")
    parser.add_argument("--strategy", default="scalar")
    parser.add_argument("--cutoff-days", type=int, default=10471)
    parser.add_argument("--threads", type=int, default=1)
    args = parser.parse_args()

    # Paired rounds: alternate the two arms inside one loop. A single pair of
    # medians from separate runs measured the same DuckDB query at 240 and 596 ms
    # on this host, so unpaired numbers are not evidence.
    con = duckdb.connect(":memory:")
    con.execute(f"SET threads={args.threads}")
    con.execute("SET memory_limit='1GB'")
    con.execute("SET preserve_insertion_order=false")
    con.execute(f"CREATE TABLE lineitem AS SELECT * FROM read_parquet('{args.parquet}')")
    if args.query == "q1_date":
        sql, params = Q1_DATE_SQL, [8766, 9131]
    else:
        sql, params = Q1_SQL, [args.cutoff_days]
    con.execute(sql, params).fetchall()

    ours = []
    theirs = []
    duck_rows = None
    bench_last = None
    for round_index in range(args.repeats):
        forward = round_index % 2 == 0
        steps = ["bench", "duckdb"] if forward else ["duckdb", "bench"]
        for step in steps:
            if step == "bench":
                bench_last = bench_once(args.bench, args.aigen, args.opt,
                                        args.plan, args.strategy)
                ours.append(bench_last["median_ns"])
            else:
                start_ns = time.perf_counter_ns()
                duck_rows = con.execute(sql, params).fetchall()
                theirs.append(time.perf_counter_ns() - start_ns)
    con.close()
    bench = bench_last
    duck_ns = statistics.median(theirs)
    own_ns = statistics.median(ours)
    if args.query == "q1_date":
        problems = []
    else:
        problems = compare(bench, duckdb_slots(duck_rows))

    report = {
        "rows": bench["rows"],
        "cutoff_days": args.cutoff_days,
        "aigen": {
            "plan": bench["plan"],
            "strategy": bench["strategy"],
            "opt_level": bench["opt_level"],
            "median_ns": own_ns,
            "samples_ns": ours,
            "ns_per_row": bench["ns_per_row"],
            "rows_per_second": bench["rows_per_second"],
            "input_gb_per_second": bench["input_gb_per_second"],
            "compile_cpu_ns": bench["compile_cpu_ns"],
            "object_bytes": bench["object_bytes"],
            "digest": bench["digest"],
            "groups": bench["groups"] if args.query == "q1" else None,
        },
        "duckdb": {
            "median_ns": duck_ns,
            "samples_ns": theirs,
            "threads": args.threads,
            "groups": duckdb_slots(duck_rows) if args.query == "q1" else None,
        },
        "aigen_over_duckdb": own_ns / duck_ns if duck_ns else None,
        "mismatches": problems,
        "boundary": [
            "both sides exclude file parsing from the timed region",
            "duckdb: C++ engine, vectorized hash aggregate over an in-memory table",
            "aigen: generated C-ABI kernel over mmap'd arrays, one call per run",
        ],
    }
    print(json.dumps(report, indent=2, default=str))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
