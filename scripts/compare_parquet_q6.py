#!/usr/bin/env python3
"""Compare the Parquet Q6 vertical slice (fused dictionary vs eager compact + flow) with DuckDB read_parquet."""
import argparse
import json
import os
import subprocess
import time
from pathlib import Path

import duckdb

from export_q6 import sha
from flow_protocol import statistics
from q6_protocol import identity as q6_identity, quiet
from source_identity import repository_identity

ROOT = Path(__file__).resolve().parents[1]
SQL = """SELECT SUM(CAST(l_extendedprice AS DECIMAL(15,2)) * CAST(l_discount AS DECIMAL(4,2))), COUNT(*)
FROM read_parquet(?)
WHERE CAST(l_shipdate AS INTEGER) >= 8766 AND CAST(l_shipdate AS INTEGER) < 9131
AND CAST(l_quantity AS INTEGER) < 24
AND CAST(l_discount AS DECIMAL(4,2)) >= 0.05 AND CAST(l_discount AS DECIMAL(4,2)) <= 0.07"""


def parquet_identity(binary, parquet, core):
    value = q6_identity(binary, parquet, core)
    sources = sorted(set(ROOT.glob("include/aigen_parquet*.h")) |
                     set(ROOT.glob("src/aigen_parquet*.c")) |
                     set(ROOT.glob("scripts/*parquet*.py")) |
                     set(ROOT.glob("include/aigen_flow*.h")) |
                     set(ROOT.glob("src/aigen_flow*.c")) |
                     {ROOT / "include/aigen_region_perf.h", ROOT / "scripts/q6_protocol.py",
                      ROOT / "scripts/export_q6.py", ROOT / "scripts/auto_plan.py", ROOT / "Makefile"})
    value["source_identity"] = {
        "git_head": value["source_identity"]["git_head"],
        "repo_digest": repository_identity(ROOT)["repo_digest"],
        "files_sha256": {str(p.relative_to(ROOT)): sha(p) for p in sources},
    }
    value["engine_config"].update({
        "input_schema": "Parquet V1 flat required; Snappy/plain/dictionary pages",
        "target": "native with prepare-compiled decode plans and mapped predicate decoders",
        "batch_rows": "parquet row group",
        "strict_exact_integer_atoms": True,
    })
    return value


class ParquetSession:
    def __init__(self, binary, parquet, strategy, core):
        args = [str(binary), str(parquet), "q6", strategy, "serve"]
        self.process = subprocess.Popen(
            args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True,
            preexec_fn=lambda: os.sched_setaffinity(0, {core}))
        try:
            self.ready = self.read()
            if self.ready.get("ready") is not True or self.ready.get("exact") is not True:
                raise RuntimeError("parquet lane did not prepare exact results")
        except BaseException:
            self.abort()
            raise

    def read(self):
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError("parquet protocol ended unexpectedly")
        return json.loads(line)

    def run(self):
        self.process.stdin.write("run\n")
        self.process.stdin.flush()
        value = self.read()
        if value.get("exact") is not True or value.get("elapsed_ns", 0) <= 0:
            raise RuntimeError("parquet timed execution failed exactness/protocol")
        result = self.ready["result"]
        if (value["revenue_atoms"], value["count"]) != (result["revenue_atoms"], result["count"]):
            raise RuntimeError("parquet result changed after preparation")
        return value

    def close(self):
        try:
            self.process.stdin.close()
            closed = self.read()
            self.process.wait(timeout=30)
            if (self.process.returncode or closed.get("closed") is not True or
                    closed.get("destroy_mapping_growth") != 0):
                raise RuntimeError("parquet lane failed zero-mapping teardown")
            return closed
        except BaseException:
            self.abort()
            raise

    def abort(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=30)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--parquet", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/release/aigen_parquet_bench"))
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 3 or not args.rounds % 2:
        raise SystemExit("comparison needs at least three odd rounds")
    os.sched_setaffinity(0, {args.core})
    binary = args.binary.resolve()
    parquet = args.parquet.resolve()
    connection = duckdb.connect()
    connection.execute("SET threads=1")
    oracle_sum, oracle_count = connection.execute(SQL, [str(parquet)]).fetchone()
    oracle_atoms = int(oracle_sum * 10000) if oracle_sum is not None else 0
    samples = {"aigen": [], "eager": [], "duckdb": []}
    perf = []
    engines = {}
    before = quiet(args.core)
    order = ["aigen", "eager", "duckdb"]
    for round_index in range(args.rounds):
        shift = round_index % len(order)
        for engine in order[shift:] + order[:shift]:
            if engine == "duckdb":
                start = time.perf_counter_ns()
                value_sum, value_count = connection.execute(SQL, [str(parquet)]).fetchone()
                elapsed = time.perf_counter_ns() - start
                atoms = int(value_sum * 10000) if value_sum is not None else 0
                if (atoms, value_count) != (oracle_atoms, oracle_count):
                    raise RuntimeError("DuckDB result changed")
                samples[engine].append(elapsed)
                continue
            strategy = "auto" if engine == "aigen" else "eager"
            session = ParquetSession(binary, parquet, strategy, args.core)
            try:
                timed = session.run()
                if (timed["revenue_atoms"], timed["count"]) != (oracle_atoms, oracle_count):
                    raise RuntimeError("parquet result differs from DuckDB oracle")
                if engine not in engines:
                    engines[engine] = session.ready
                else:
                    previous = engines[engine]
                    if (previous["strategy"] != session.ready["strategy"] or
                            previous["object_hash"] != session.ready["object_hash"]):
                        raise RuntimeError("parquet engine identity changed between visits")
                samples[engine].append(timed["elapsed_ns"])
                perf.append(timed["perf"])
                session.close()
            except BaseException:
                session.abort()
                raise
    after = quiet(args.core)
    connection.close()
    medians, mad = {}, {}
    for engine, values in samples.items():
        middle, relative = statistics(values)
        medians[engine] = middle
        mad[engine] = relative
    host_quiet = {"before": before, "after": after,
                  "verified": before["quiet"] and after["quiet"]}
    eligible = host_quiet["verified"] and all(value <= 0.10 for value in mad.values())
    aigen = engines["aigen"]
    eager = engines["eager"]
    value = dict(parquet_identity(binary, parquet, args.core))
    value.update({
        "tool": "compare_parquet_q6",
        "duckdb_version": duckdb.__version__,
        "query": SQL,
        "parquet_file": parquet.name,
        "features": aigen["column_features"],
        "recommended_strategy": aigen["recommended"],
        "recommendation_reason": aigen["reason"],
        "selected_strategy": aigen["strategy"],
        "requested_strategy": aigen["requested"],
        "eager_strategy": eager["strategy"],
        "protocol": {
            "rounds": args.rounds,
            "order": "alternating paired",
            "threads": 1,
            "live_lanes": 1,
            "load_compile_oracle_warmup_timed": False,
            "scope": "ai-gen timed path executes prepare-compiled Snappy page plans over compressed literal bytes, materializes all price output bytes, decodes dictionary indices through generated LLVM decoders with dictionary-to-feature maps and runs the feature-only JIT filter/aggregate; DuckDB read_parquet SQL includes scan/decode/filter/aggregate; process startup, ai-gen compile/oracle/warmup and DuckDB connection setup/warmup are excluded",
        },
        "exact": True,
        "revenue_atoms": oracle_atoms,
        "count": oracle_count,
        "samples_ns": samples,
        "median_ns": medians,
        "relative_mad": mad,
        "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
        "eager_over_duckdb": medians["eager"] / medians["duckdb"],
        "eager_over_aigen": medians["eager"] / medians["aigen"],
        "host_quiet": host_quiet,
        "eligible": eligible,
        "engines": {
            "aigen": {key: aigen[key] for key in
                      ("requested", "strategy", "recommended", "reason",
                       "object_hash", "object_bytes", "compile_cpu_ns", "target",
                       "input_load_ns", "oracle_ns", "prepare_wall_ns",
                       "startup_wall_ns", "decode_plans", "plan_ops",
                       "plan_bytes")},
            "eager": {key: eager[key] for key in
                      ("requested", "strategy", "recommended", "reason",
                       "object_hash", "object_bytes", "compile_cpu_ns", "target",
                       "input_load_ns", "oracle_ns", "prepare_wall_ns", "startup_wall_ns")},
        },
        "aigen_region_perf": perf,
        "scope": "TPC-H Q6 plan-driven vertical slice; not unmodified SQL text parsing; TPC-H completeness remains 4/22 and general_sota stays false",
    })
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({key: value[key] for key in
                      ("selected_strategy", "median_ns", "relative_mad",
                       "aigen_over_duckdb", "eager_over_duckdb", "eager_over_aigen", "eligible")}))


if __name__ == "__main__":
    main()
