#!/usr/bin/env python3
"""Compare the feature-selected Parquet write arm with DuckDB COPY."""
import argparse
import json
import os
import shutil
import subprocess
import tempfile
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


def identity(binary, input_file, source_parquet, core):
    value = q6_identity(binary, input_file, core)
    sources = sorted(set(ROOT.glob("include/aigen_parquet*.h")) |
                     set(ROOT.glob("src/aigen_parquet*.c")) |
                     set(ROOT.glob("scripts/*parquet*.py")) |
                     {ROOT / "include/aigen_flow.h", ROOT / "include/aigen_region_perf.h",
                      ROOT / "scripts/q6_protocol.py", ROOT / "scripts/export_q6.py",
                      ROOT / "scripts/auto_plan.py", ROOT / "Makefile"})
    value["source_identity"] = {
        "git_head": value["source_identity"]["git_head"],
        "repo_digest": repository_identity(ROOT)["repo_digest"],
        "files_sha256": {str(path.relative_to(ROOT)): sha(path) for path in sources},
    }
    value["engine_config"].update({
        "input_schema": "AIGFLOW1 compact Q6 columns",
        "output_schema": "Parquet V1 flat required Q6 columns",
        "target": "feature-mixed writer with native JIT encode lane",
        "io_scope": "timed path includes encode, compression and direct unbuffered write/close from reusable scratch buffers",
        "row_group_rows": 131072,
    })
    value["source_parquet"] = source_parquet.name
    value["source_parquet_sha256"] = sha(source_parquet)
    return value


class WriteSession:
    def __init__(self, binary, input_file, output_file, strategy, core):
        args = [str(binary), str(input_file), str(output_file), strategy, "serve"]
        self.process = subprocess.Popen(
            args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True,
            preexec_fn=lambda: os.sched_setaffinity(0, {core}))
        try:
            self.ready = self.read()
            if self.ready.get("ready") is not True or self.ready.get("exact") is not True:
                raise RuntimeError("parquet writer lane did not prepare exact results")
        except BaseException:
            self.abort()
            raise

    def read(self):
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError("parquet writer protocol ended unexpectedly")
        return json.loads(line)

    def run(self):
        self.process.stdin.write("run\n")
        self.process.stdin.flush()
        value = self.read()
        if value.get("exact") is not True or value.get("elapsed_ns", 0) <= 0:
            raise RuntimeError("parquet writer timed execution failed exactness/protocol")
        return value

    def close(self):
        try:
            self.process.stdin.close()
            closed = self.read()
            self.process.wait(timeout=60)
            if (self.process.returncode or closed.get("closed") is not True or
                    closed.get("destroy_mapping_growth") != 0):
                raise RuntimeError("parquet writer failed zero-mapping teardown")
            return closed
        except BaseException:
            self.abort()
            raise

    def abort(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=60)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--source-parquet", type=Path, required=True)
    parser.add_argument("--binary", type=Path,
                        default=Path("build/release/aigen_parquet_write_bench"))
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--strategy", default="auto")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 3 or not args.rounds % 2:
        raise SystemExit("comparison needs at least three odd rounds")
    os.sched_setaffinity(0, {args.core})
    binary = args.binary.resolve()
    input_file = args.input.resolve()
    source_parquet = args.source_parquet.resolve()
    workdir = Path(tempfile.mkdtemp(prefix="aigen-pw-compare-"))
    aigen_out = workdir / "aigen.parquet"
    duck_out = workdir / "duckdb.parquet"
    connection = duckdb.connect()
    connection.execute("SET threads=1")
    connection.execute("SET preserve_insertion_order=false")
    connection.execute("""CREATE TABLE q6_write AS SELECT
CAST(l_shipdate AS INTEGER) l_shipdate, CAST(l_quantity AS DOUBLE) l_quantity,
CAST(l_extendedprice AS DOUBLE) l_extendedprice, CAST(l_discount AS DOUBLE) l_discount
FROM read_parquet(?)""", [str(source_parquet)])
    oracle_sum, oracle_count = connection.execute(SQL, [str(source_parquet)]).fetchone()
    oracle_atoms = int(oracle_sum * 10000) if oracle_sum is not None else 0
    connection.execute("COPY q6_write TO ? (FORMAT PARQUET, COMPRESSION SNAPPY)",
                       [str(duck_out)])
    duck_bytes = duck_out.stat().st_size
    samples = {"aigen": [], "duckdb": []}
    perf = []
    engines = {}
    before = quiet(args.core)
    order = ["aigen", "duckdb"]
    try:
        for round_index in range(args.rounds):
            shift = round_index % 2
            for engine in order[shift:] + order[:shift]:
                if engine == "duckdb":
                    start = time.perf_counter_ns()
                    connection.execute("COPY q6_write TO ? (FORMAT PARQUET, COMPRESSION SNAPPY)",
                                       [str(duck_out)])
                    elapsed = time.perf_counter_ns() - start
                    samples[engine].append(elapsed)
                    if duck_out.stat().st_size != duck_bytes:
                        raise RuntimeError("DuckDB output size changed")
                    value = connection.execute(SQL, [str(duck_out)]).fetchone()
                    atoms = int(value[0] * 10000) if value[0] is not None else 0
                    if (atoms, value[1]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("DuckDB COPY output changed result")
                    continue
                session = WriteSession(binary, input_file, aigen_out,
                                       args.strategy, args.core)
                try:
                    timed = session.run()
                    result = session.ready["result"]
                    if (result["revenue_atoms"], result["count"]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("aigen write result differs from DuckDB oracle")
                    value = connection.execute(SQL, [str(aigen_out)]).fetchone()
                    atoms = int(value[0] * 10000) if value[0] is not None else 0
                    if (atoms, value[1]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("aigen written Parquet differs from DuckDB oracle")
                    if engine not in engines:
                        engines[engine] = session.ready
                    elif engines[engine]["strategy"] != session.ready["strategy"]:
                        raise RuntimeError("aigen write strategy changed between visits")
                    samples[engine].append(timed["elapsed_ns"])
                    perf.append(timed["perf"])
                    engines[engine]["bytes"] = timed["bytes"]
                    engines[engine]["payload_bytes"] = timed["payload_bytes"]
                    engines[engine]["bytes_per_row"] = timed["bytes_per_row"]
                    session.close()
                except BaseException:
                    session.abort()
                    raise
        after = quiet(args.core)
    finally:
        connection.close()
        shutil.rmtree(workdir, ignore_errors=True)
    medians, mad = {}, {}
    for engine, values in samples.items():
        middle, relative = statistics(values)
        medians[engine] = middle
        mad[engine] = relative
    host_quiet = {"before": before, "after": after,
                  "verified": before["quiet"] and after["quiet"]}
    eligible = host_quiet["verified"] and all(value <= 0.10 for value in mad.values())
    aigen = engines["aigen"]
    elapsed_s = medians["aigen"] / 1e9
    duck_elapsed_s = medians["duckdb"] / 1e9
    value = dict(identity(binary, input_file, source_parquet, args.core))
    value.update({
        "tool": "compare_parquet_write",
        "duckdb_version": duckdb.__version__,
        "query": SQL,
        "strategy": aigen["strategy"],
        "requested_strategy": args.strategy,
        "features": aigen["features"],
        "dictionary_mask": aigen["dictionary_mask"],
        "codec": aigen["codec"],
        "row_group_rows": aigen["row_group_rows"],
        "protocol": {
            "rounds": args.rounds,
            "order": "alternating paired",
            "threads": 1,
            "live_lanes": 1,
            "load_compile_oracle_warmup_timed": False,
            "scope": "ai-gen timed path writes from preloaded compact columns and includes dictionary build, per-column codec policy, width-specialized native JIT or scalar page encoding, Snappy compression and direct unbuffered file write/close from reusable scratch buffers; DuckDB COPY times in-memory table scan, Parquet encode/compress and file write; process startup, input load, feature probe, JIT compile, warmup and read-back verification are excluded",
        },
        "exact": True,
        "revenue_atoms": oracle_atoms,
        "count": oracle_count,
        "samples_ns": samples,
        "median_ns": medians,
        "relative_mad": mad,
        "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
        "aigen_bytes": aigen["bytes"],
        "duckdb_bytes": duck_bytes,
        "aigen_over_duckdb_bytes": aigen["bytes"] / duck_bytes,
        "aigen_payload_bytes": aigen["payload_bytes"],
        "aigen_bytes_per_row": aigen["bytes_per_row"],
        "aigen_throughput_bytes_per_s": aigen["bytes"] / elapsed_s,
        "duckdb_throughput_bytes_per_s": duck_bytes / duck_elapsed_s,
        "host_quiet": host_quiet,
        "eligible": eligible,
        "aigen_ready": {key: aigen[key] for key in
                        ("requested", "strategy", "use_jit", "codec",
                         "dictionary_mask", "codec_policy", "snappy_mask",
                         "snappy_skip", "row_group_rows", "features",
                         "compile_wall_ns", "compile_cpu_ns", "object_bytes",
                         "object_hash", "target", "input_load_ns",
                         "probe_ns", "startup_wall_ns")},
        "aigen_region_perf": perf,
        "scope": "plan-driven Parquet write vertical slice with a width-specialized JIT encode lane and scalar fallback; output is externally read back by DuckDB with exact Q6 atoms/count",
    })
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({key: value[key] for key in
                      ("strategy", "median_ns", "relative_mad",
                       "aigen_over_duckdb", "aigen_bytes", "duckdb_bytes",
                       "aigen_over_duckdb_bytes", "eligible")}))


if __name__ == "__main__":
    main()
