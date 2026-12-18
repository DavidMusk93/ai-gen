#!/usr/bin/env python3
"""Pair the planner-selected flow kernel with complete exact-decimal DuckDB Q1 or Q6."""
import argparse
import json
import math
import os
import statistics as stats
import time
from pathlib import Path

import duckdb

from export_q6 import sha
from flow_protocol import FlowSession, PackageEnergy, identity, quiet, statistics

SQL_Q1 = """SELECT returnflag, linestatus, SUM(quantity), SUM(price),
SUM(price * (1 - discount)), SUM(price * (1 - discount) * (1 + tax)),
AVG(quantity), AVG(price), AVG(discount), COUNT(*) FROM q1
WHERE shipdate <= 10471 GROUP BY returnflag, linestatus ORDER BY returnflag, linestatus"""
SQL_Q6 = """SELECT SUM(price * discount), COUNT(*) FROM q6
WHERE shipdate >= 8766 AND shipdate < 9131
AND quantity < 24 AND discount >= 0.05 AND discount <= 0.07"""
AVG_REL_BOUND = 1e-12
AVG_ABS_BOUND = 1e-12


def compare_result(value, oracle, discount_sums):
    observed = []
    present = set()
    for row in oracle:
        group = ("A", "N", "R").index(row[0]) * 2 + ("F", "O").index(row[1])
        present.add(group)
        exact = [int(row[2]), int(row[3] * 100), int(row[4] * 10000),
                 int(row[5] * 1000000), discount_sums[(row[0], row[1])], row[9]]
        if value["sums"][group] != exact:
            raise RuntimeError("flow/DuckDB exact integer SUM/COUNT mismatch")
        for actual, expected in zip(value["means"][group], row[6:9]):
            observed.append(abs(actual - expected))
            if not math.isclose(actual, expected, rel_tol=AVG_REL_BOUND, abs_tol=AVG_ABS_BOUND):
                raise RuntimeError("flow/DuckDB AVG exceeds predeclared floating point bound")
    for group in set(range(6)) - present:
        if any(value["sums"][group]) or any(value["means"][group]):
            raise RuntimeError("flow produced an absent SQL group")
    return max(observed, default=0)


def compare_q6_result(value, revenue_atoms, count):
    if len(value["sums"]) != 1 or value["sums"][0] != [revenue_atoms, count]:
        raise RuntimeError("flow/DuckDB exact Q6 revenue/count mismatch")
    if len(value["means"]) != 1 or any(any(row) for row in value["means"]):
        raise RuntimeError("flow produced Q6 means")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--parquet", type=Path, required=True)
    parser.add_argument("--plan", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/release/aigen_flow_bench"))
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 3 <= args.rounds <= 101 or not args.rounds % 2:
        raise SystemExit("comparison requires 3..101 odd rounds")
    plan = json.loads(args.plan.read_text())
    carried = plan["carried_forward"]
    if len(carried) != 1 or len(plan["per_plan"]) != 1 or not plan["per_plan"][0]["resolved"]:
        raise SystemExit("flow comparison requires one resolved planner-selected candidate")
    query, strategy, level = carried[0].split("/")
    if query not in {"q1_flow", "q6_flow"} or strategy not in {"direct", "masked", "packed", "vector"} or level != "O3":
        raise SystemExit("flow comparison requires a Q1 or Q6 direct/masked/packed/vector O3 plan")
    flow_query = query.removesuffix("_flow")
    binary = args.binary.resolve()
    metadata = identity(binary, args.input, args.core)
    os.sched_setaffinity(0, {args.core})
    connection = duckdb.connect()
    connection.execute("SET threads=1")
    if flow_query == "q1":
        query_sql = SQL_Q1
        connection.execute("""CREATE TABLE q1 AS SELECT CAST(l_shipdate AS INTEGER) shipdate,
CAST(l_quantity AS BIGINT) quantity, CAST(l_extendedprice AS DECIMAL(15,2)) price,
CAST(l_discount AS DECIMAL(4,2)) discount, CAST(l_tax AS DECIMAL(4,2)) tax,
l_returnflag returnflag, l_linestatus linestatus FROM read_parquet(?)""", [str(args.parquet)])
        oracle = connection.execute(query_sql).fetchall()
        audit = connection.execute("""SELECT returnflag, linestatus, SUM(discount) FROM q1
WHERE shipdate <= 10471 GROUP BY returnflag, linestatus""").fetchall()
        discount_sums = {(r, s): int(total * 100) for r, s, total in audit}

        def duckdb_run():
            return connection.execute(query_sql).fetchall()

        def validate_external(value):
            if value != oracle:
                raise RuntimeError("DuckDB exact result changed")

        def validate_aigen(value):
            return compare_result(value, oracle, discount_sums)

        query_meta = {"exact_integer_sums_counts": True, "strict_ir_means_match_c": True}
    else:
        query_sql = SQL_Q6
        connection.execute("""CREATE TABLE q6 AS SELECT CAST(l_shipdate AS INTEGER) shipdate,
CAST(l_quantity AS INTEGER) quantity, CAST(l_extendedprice AS DECIMAL(15,2)) price,
CAST(l_discount AS DECIMAL(4,2)) discount FROM read_parquet(?)""", [str(args.parquet)])
        oracle_q6 = connection.execute(query_sql).fetchone()
        oracle_sum, oracle_count = oracle_q6
        revenue_atoms = int(oracle_sum * 10000) if oracle_sum is not None else 0

        def duckdb_run():
            return connection.execute(query_sql).fetchone()

        def validate_external(value):
            if value != oracle_q6:
                raise RuntimeError("DuckDB exact result changed")

        def validate_aigen(value):
            compare_q6_result(value, revenue_atoms, oracle_count)
            return 0

        query_meta = {"exact_integer_sum_count": True, "revenue_atoms": revenue_atoms,
                      "count": oracle_count}
    session = FlowSession(binary, args.input, flow_query, strategy, args.core)
    samples = {"aigen": [], "duckdb": []}
    perf, mean_deltas = [], []
    energy = PackageEnergy(args.core)
    energy_samples = {"aigen": [], "duckdb": []}
    try:
        mean_deltas.append(validate_aigen(session.ready))
        duckdb_run()
        before = quiet(args.core)
        for index in range(args.rounds):
            for engine in (("aigen", "duckdb") if index % 2 == 0 else ("duckdb", "aigen")):
                energy_before = energy.read()
                if engine == "aigen":
                    value = session.run()
                    samples[engine].append(value["elapsed_ns"])
                    perf.append(value["perf"])
                else:
                    start = time.perf_counter_ns()
                    external = duckdb_run()
                    samples[engine].append(time.perf_counter_ns() - start)
                # End energy scope before validation for both engines.
                energy_samples[engine].append(energy.delta(energy_before, energy.read()))
                if engine == "aigen":
                    delta = validate_aigen(value)
                    if flow_query == "q1":
                        mean_deltas.append(delta)
                else:
                    validate_external(external)
        after = quiet(args.core)
        closed = session.close()
    except BaseException:
        session.abort()
        raise
    finally:
        connection.close()
    medians = {engine: statistics(v)[0] for engine, v in samples.items()}
    mad = {engine: statistics(v)[1] for engine, v in samples.items()}
    energy_median = {engine: {domain: stats.median(v[domain] for v in rows) for domain in energy.paths}
                     for engine, rows in energy_samples.items()}
    energy_mad = {engine: {domain: statistics([v[domain] for v in rows])[1] for domain in energy.paths}
                  for engine, rows in energy_samples.items()}
    host_quiet = {"before": before, "after": after, "verified": before["quiet"] and after["quiet"]}
    value = dict(metadata, tool="compare_flow_" + flow_query, duckdb_version=duckdb.__version__,
                 strategy=strategy, planner=plan, parquet_sha256=sha(args.parquet), query=query_sql,
                 protocol={"rounds": args.rounds, "order": "alternating paired", "threads": 1,
                           "live_lanes": 1, "batch_rows": 2048, "load_compile_oracle_warmup_timed": False},
                 **query_meta, samples_ns=samples, median_ns=medians, relative_mad=mad,
                 aigen_over_duckdb=medians["aigen"] / medians["duckdb"],
                 host_quiet=host_quiet, eligible=host_quiet["verified"] and all(v <= .10 for v in mad.values()),
                 aigen_target=session.ready, aigen_teardown=closed, aigen_region_perf=perf,
                 energy_joules={"status": "ok" if energy.paths else "unavailable", "error": energy.error,
                                "package_id": energy.package,
                                "scope": "package and DRAM separately; includes background/idle and ai-gen IPC; no subtraction or sum",
                                "samples": energy_samples, "median": energy_median, "relative_mad": energy_mad,
                                "eligible": bool(energy.paths) and host_quiet["verified"] and
                                all(v <= .10 for domains in energy_mad.values() for v in domains.values())},
                 scope=("complete Q1; source-order encoded11B versus in-memory exact DECIMAL DuckDB table; "
                        "SQL dispatch/fetch included for DuckDB; loader and startup excluded for both"
                        if flow_query == "q1" else
                        "complete Q6; source-order encoded11B versus in-memory exact DECIMAL DuckDB table; "
                        "Q6 revenue atoms and audit COUNT; SQL dispatch/fetch included for DuckDB; "
                        "loader and startup excluded for both"))
    if flow_query == "q1":
        value["external_avg"] = {"relative_bound": AVG_REL_BOUND, "absolute_bound": AVG_ABS_BOUND,
                                 "maximum_observed_absolute_delta": max(mean_deltas)}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({k: value[k] for k in ("duckdb_version", "strategy", "median_ns", "relative_mad", "aigen_over_duckdb", "eligible")}))


if __name__ == "__main__":
    main()
