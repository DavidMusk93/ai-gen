#!/usr/bin/env python3
"""Compare the Vortex-inspired lightweight columnar Q6 source with DuckDB Parquet reads."""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import tempfile
from pathlib import Path

import duckdb

from export_q6 import sha
from flow_protocol import statistics as mad_statistics
from q6_protocol import quiet
from source_identity import repository_identity

ROOT = Path(__file__).resolve().parents[1]
SQL = """SELECT SUM(CAST(l_extendedprice AS DECIMAL(15,2)) * CAST(l_discount AS DECIMAL(4,2))),
COUNT(*) FROM read_parquet(?) WHERE CAST(l_shipdate AS INTEGER) >= 8766
AND CAST(l_shipdate AS INTEGER) < 9131 AND CAST(l_quantity AS INTEGER) < 24
AND CAST(l_discount AS DECIMAL(4,2)) >= 0.05
AND CAST(l_discount AS DECIMAL(4,2)) <= 0.07"""


def source_identity(binary, input_file, parquet_file, core):
    sources = sorted(
        set(ROOT.glob("include/aigen_vortex*.h")) |
        set(ROOT.glob("src/aigen_vortex*.c")) |
        {ROOT / "scripts/compare_vortex_source.py", ROOT / "Makefile"})
    return {
        "git_head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                            text=True).strip(),
        "repo_digest": repository_identity(ROOT)["repo_digest"],
        "files_sha256": {str(path.relative_to(ROOT)): sha(path) for path in sources},
        "binary_sha256": sha(binary),
        "input_flow": input_file.name,
        "input_flow_sha256": sha(input_file),
        "input_parquet": parquet_file.name,
        "input_parquet_sha256": sha(parquet_file),
        "core": core,
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--parquet", type=Path, required=True)
    parser.add_argument("--binary", type=Path,
                        default=Path("build/aigen_vortex_source_bench"))
    parser.add_argument("--core", type=int, default=60)
    parser.add_argument("--rounds", type=int, default=11)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 3 or not args.rounds % 2:
        raise SystemExit("comparison needs at least three odd rounds")
    os.sched_setaffinity(0, {args.core})
    binary = args.binary.resolve()
    input_file = args.input.resolve()
    parquet_file = args.parquet.resolve()
    workdir = Path(tempfile.mkdtemp(prefix="aigen-vortex-source-"))
    encoded = workdir / "q6.aigv"
    q6_parquet = workdir / "q6_4col.parquet"
    connection = duckdb.connect()
    connection.execute("SET threads=1")
    try:
        connection.execute(
            """COPY (SELECT CAST(l_shipdate AS INTEGER) l_shipdate,
            CAST(l_quantity AS DOUBLE) l_quantity,
            CAST(l_extendedprice AS DOUBLE) l_extendedprice,
            CAST(l_discount AS DOUBLE) l_discount
            FROM read_parquet(?)) TO ? (FORMAT PARQUET, COMPRESSION SNAPPY)""",
            [str(parquet_file), str(q6_parquet)])
        oracle = connection.execute(SQL, [str(q6_parquet)]).fetchone()
        oracle_atoms = int(oracle[0] * 10000)
        oracle_count = oracle[1]
        write = subprocess.run(
            [str(binary), str(input_file), str(encoded), "write"],
            cwd=ROOT, capture_output=True, text=True, check=True)
        write_value = json.loads(write.stdout.strip())
        if not encoded.exists() or encoded.stat().st_size != write_value["bytes"]:
            raise RuntimeError("vortex source write size mismatch")
        before = quiet(args.core)
        samples = {"aigen": [], "duckdb": []}
        scan_meta = None
        order = ["aigen", "duckdb"]
        for round_index in range(args.rounds):
            shift = round_index % 2
            for engine in order[shift:] + order[:shift]:
                if engine == "aigen":
                    run = subprocess.run(
                        [str(binary), str(input_file), str(encoded), "scan", "1"],
                        cwd=ROOT, capture_output=True, text=True, check=True)
                    value = json.loads(run.stdout.strip())
                    if (value["sum"], value["count"]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("aigen vortex scan differs from DuckDB oracle")
                    samples["aigen"].append(value["open_ns"] + value["scan_ns"])
                    scan_meta = value
                else:
                    import time
                    started = time.perf_counter_ns()
                    value = connection.execute(SQL, [str(q6_parquet)]).fetchone()
                    elapsed = time.perf_counter_ns() - started
                    atoms = int(value[0] * 10000) if value[0] is not None else 0
                    if (atoms, value[1]) != (oracle_atoms, oracle_count):
                        raise RuntimeError("DuckDB oracle changed")
                    samples["duckdb"].append(elapsed)
        after = quiet(args.core)
        duckdb_bytes = q6_parquet.stat().st_size
    finally:
        connection.close()
        shutil.rmtree(workdir, ignore_errors=True)
    medians = {name: statistics.median(values) for name, values in samples.items()}
    mads = {name: mad_statistics(values)[1] for name, values in samples.items()}
    host_quiet = {"before": before, "after": after,
                  "verified": before["quiet"] and after["quiet"]}
    receipt = {
        "tool": "compare_vortex_source",
        "duckdb_version": duckdb.__version__,
        "query": SQL,
        "rows": write_value["rows"],
        "blocks": write_value["blocks"],
        "aigen_bytes": write_value["bytes"],
        "duckdb_parquet_bytes": duckdb_bytes,
        "encode_ns": write_value["elapsed_ns"],
        "samples_ns": samples,
        "median_ns": medians,
        "relative_mad": mads,
        "aigen_over_duckdb": medians["aigen"] / medians["duckdb"],
        "bytes_ratio": write_value["bytes"] / max(1, duckdb_bytes),
        "exact": True,
        "revenue_atoms": oracle_atoms,
        "count": oracle_count,
        "scan": scan_meta,
        "host_quiet": host_quiet,
        "eligible": host_quiet["verified"] and all(v <= 0.10 for v in mads.values()),
        "source_identity": source_identity(binary, input_file, parquet_file, args.core),
        "protocol": {
            "rounds": args.rounds,
            "order": "alternating paired",
            "threads": 1,
            "aigen_scope": "open includes mmap and footer parse; scan includes block zone pruning, compressed-domain predicate evaluation and late price bit extraction",
            "duckdb_scope": "read_parquet on the same four-column SNAPPY Parquet copy",
            "load_or_oracle_timed": False,
        },
    }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps({"median_ns": medians, "aigen_over_duckdb": receipt["aigen_over_duckdb"],
                      "aigen_bytes": receipt["aigen_bytes"], "bytes_ratio": receipt["bytes_ratio"],
                      "eligible": receipt["eligible"]}, indent=2))


if __name__ == "__main__":
    main()
