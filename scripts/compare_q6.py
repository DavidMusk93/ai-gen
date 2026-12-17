#!/usr/bin/env python3
"""Compare the planner-carried Q6 candidate with exact DuckDB DECIMAL Q6."""
import argparse
import json
import os
import statistics
import subprocess
import time
from pathlib import Path

import duckdb

from q6_protocol import PackageEnergy, identity, quiet

SQL = """SELECT SUM(price * discount), COUNT(*) FROM q6
WHERE shipdate >= 8766 AND shipdate < 9131
AND quantity < 24 AND discount >= 0.05 AND discount <= 0.07"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--parquet", type=Path, required=True)
    parser.add_argument("--plan", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/aigen_q6_bench"))
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 3 or not args.rounds % 2:
        raise SystemExit("comparison needs at least three odd rounds")
    plan = json.loads(args.plan.read_text())
    carried = plan["carried_forward"]
    if len(carried) != 1 or not plan["per_plan"][0]["resolved"]:
        raise SystemExit("Q6 requires one resolved planner-carried candidate")
    shape = carried[0].split("/")[1]
    os.sched_setaffinity(0, {args.core})
    connection = duckdb.connect()
    connection.execute("SET threads=1")
    connection.execute("""CREATE TABLE q6 AS SELECT CAST(l_shipdate AS INTEGER) shipdate,
       CAST(l_quantity AS INTEGER) quantity, CAST(l_extendedprice AS DECIMAL(15,2)) price,
       CAST(l_discount AS DECIMAL(4,2)) discount FROM read_parquet(?)""", [str(args.parquet)])
    oracle_sum, oracle_count = connection.execute(SQL).fetchone()
    oracle_atoms = int(oracle_sum * 10000) if oracle_sum is not None else 0
    binary = args.binary.resolve()
    process = subprocess.Popen([str(binary), str(args.input), "serve", shape],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    samples, perf = {"aigen": [], "duckdb": []}, []
    energy = PackageEnergy(args.core)
    energy_samples = {"aigen": [], "duckdb": []}
    try:
        ready = json.loads(process.stdout.readline())
        if not ready.get("ready"):
            raise RuntimeError("Q6 lane failed to prepare")
        connection.execute(SQL).fetchone()
        # The owner is idle while snapshots are collected; neither engine runs.
        before = quiet(args.core)
        for round_index in range(args.rounds):
            for engine in (("aigen", "duckdb") if round_index % 2 == 0 else ("duckdb", "aigen")):
                energy_before = energy.read()
                if engine == "aigen":
                    process.stdin.write("run\n"); process.stdin.flush()
                    value = json.loads(process.stdout.readline())
                    if (value["revenue_atoms"], value["count"]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("Q6 exact SUM/COUNT mismatch")
                    samples[engine].append(value["elapsed_ns"]); perf.append(value["perf"])
                else:
                    start = time.perf_counter_ns()
                    value_sum, value_count = connection.execute(SQL).fetchone()
                    elapsed = time.perf_counter_ns() - start
                    atoms = int(value_sum * 10000) if value_sum is not None else 0
                    if (atoms, value_count) != (oracle_atoms, oracle_count):
                        raise RuntimeError("DuckDB result changed")
                    samples[engine].append(elapsed)
                energy_samples[engine].append(energy.delta(energy_before, energy.read()))
        after = quiet(args.core)
    finally:
        process.stdin.close()
        process.wait(timeout=30)
    if process.returncode:
        raise RuntimeError(process.stderr.read())
    connection.close()
    medians = {engine: statistics.median(values) for engine, values in samples.items()}
    mad = {engine: statistics.median(abs(v - medians[engine]) for v in values) / medians[engine]
           for engine, values in samples.items()}
    energy_median = {engine: {domain: statistics.median(v[domain] for v in values)
                             for domain in energy.paths}
                     for engine, values in energy_samples.items()}
    energy_mad = {engine: {domain: statistics.median(abs(v[domain] - energy_median[engine][domain])
                                                   for v in values) / energy_median[engine][domain]
                          if energy_median[engine][domain] else 1 for domain in energy.paths}
                  for engine, values in energy_samples.items()}
    value = identity(binary, args.input, args.core)
    value.update({"tool": "compare_q6", "duckdb_version": duckdb.__version__,
                  "shape": shape, "planner": plan, "protocol": {"rounds": args.rounds,
                  "order": "alternating paired", "threads": 1, "live_lanes": 1,
                  "load_compile_oracle_warmup_timed": False}, "query": SQL,
                  "exact": True, "revenue_atoms": oracle_atoms, "count": oracle_count,
                  "samples_ns": samples, "median_ns": medians, "relative_mad": mad,
                  "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
                  "host_quiet": {"before": before, "after": after,
                                 "verified": before["quiet"] and after["quiet"]},
                  "eligible": before["quiet"] and after["quiet"] and all(v <= .10 for v in mad.values()),
                  "aigen_target": ready, "aigen_region_perf": perf,
                  "energy_joules": {"status": "ok" if energy.paths else "unavailable",
                                    "error": energy.error, "package_id": energy.package,
                                    "scope": "selected CPU package and its DRAM; includes background/idle and ai-gen IPC; domains reported separately, no subtraction or sum",
                                    "samples": energy_samples, "median": energy_median,
                                    "relative_mad": energy_mad,
                                    "eligible": bool(energy.paths) and before["quiet"] and after["quiet"] and
                                    all(v <= .10 for domains in energy_mad.values() for v in domains.values())},
                  "scope": "both in-memory; ai-gen encoded8B vs DuckDB exact DECIMAL table; Q6 SUM plus audit COUNT; SQL dispatch/fetch included for DuckDB"})
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({key: value[key] for key in ("duckdb_version", "shape", "median_ns", "relative_mad", "aigen_over_duckdb", "eligible")}))


if __name__ == "__main__":
    main()
