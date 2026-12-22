#!/usr/bin/env python3
"""Measure alternating write strategies; delegate the choice to auto-plan."""
import argparse
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

from export_q6 import sha
from flow_protocol import statistics
from q6_protocol import identity as q6_identity, quiet
from source_identity import repository_identity

ROOT = Path(__file__).resolve().parents[1]
STRATEGIES = ("plain_snappy", "adaptive_snappy", "adaptive_raw",
              "adaptive_mixed", "adaptive_mixed_fast",
              "adaptive_mixed_turbo", "adaptive_mixed_max",
              "adaptive_mixed_turbo_scalar")


def write_identity(binary, input_file, core):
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
        "target": "feature-mixed writer with native JIT encode lane and C fallback",
        "io_scope": "direct unbuffered page writes from reusable scratch buffers and close included in timed path",
        "row_group_rows": 131072,
    })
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
        if value["revenue_atoms"] != self.ready["result"]["revenue_atoms"] or \
                value["count"] != self.ready["result"]["count"]:
            raise RuntimeError("parquet writer result changed after preparation")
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
    parser.add_argument("--binary", type=Path,
                        default=Path("build/release/aigen_parquet_write_bench"))
    parser.add_argument("--rounds", type=int, default=7)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--strategies", default=",".join(STRATEGIES))
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 3 <= args.rounds <= 51 or not args.rounds % 2:
        raise SystemExit("write grid needs 3..51 odd rounds")
    strategies = args.strategies.split(",")
    if (len(strategies) < 2 or len(set(strategies)) != len(strategies) or
            any(name not in STRATEGIES for name in strategies)):
        raise SystemExit("write grid needs two or more distinct known write strategies")
    binary = args.binary.resolve()
    input_file = args.input.resolve()
    metadata = write_identity(binary, input_file, args.core)
    workdir = Path(tempfile.mkdtemp(prefix="aigen-pw-grid-"))
    try:
        before = quiet(args.core)
        visits = {strategy: [] for strategy in strategies}
        result = None
        features = None
        for index in range(args.rounds):
            shift = index % len(strategies)
            order = strategies[shift:] + strategies[:shift]
            for strategy in order:
                output_file = workdir / f"{strategy}.parquet"
                session = WriteSession(binary, input_file, output_file, strategy, args.core)
                try:
                    timed = session.run()
                    ready = session.ready
                    current = {"revenue_atoms": ready["result"]["revenue_atoms"],
                               "count": ready["result"]["count"]}
                    if result is None:
                        result = current
                        features = {"features": ready["features"],
                                    "dictionary_mask": ready["dictionary_mask"],
                                    "codec": ready["codec"],
                                    "row_group_rows": ready["row_group_rows"]}
                    if current != result:
                        raise RuntimeError("write strategies disagree before timing")
                    visits[strategy].append({"ready": ready, "timed": timed,
                                             "closed": session.close()})
                except BaseException:
                    session.abort()
                    raise
        after = quiet(args.core)
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
    host_quiet = {"before": before, "after": after,
                  "verified": before["quiet"] and after["quiet"]}
    candidates = []
    for strategy, rows in visits.items():
        samples = [row["timed"]["elapsed_ns"] for row in rows]
        middle, mad = statistics(samples)
        byte_sizes = {row["timed"]["bytes"] for row in rows}
        if len(byte_sizes) != 1:
            raise RuntimeError("write output size changed between visits")
        bytes_written = byte_sizes.pop()
        medians_bytes = [row["timed"]["bytes"] for row in rows]
        candidates.append({
            "plan": "q6_parquet_write",
            "strategy": strategy,
            "opt_level": 3,
            "prepared": True,
            "exact": True,
            "timed_protocol_verified": True,
            "destroy_mapping_growth": 0,
            "eligible": mad <= .10 and host_quiet["verified"],
            "median_ns": middle,
            "relative_mad": mad,
            "samples_ns": samples,
            "compile_cpu_ns": 0,
            "object_bytes": 0,
            "bytes": bytes_written,
            "bytes_per_row": rows[0]["timed"]["bytes_per_row"],
            "payload_bytes": rows[0]["timed"]["payload_bytes"],
            "row_groups": rows[0]["timed"]["row_groups"],
            "dictionary_chunks": rows[0]["timed"]["dictionary_chunks"],
            "pages": rows[0]["timed"]["pages"],
            "codec": rows[0]["timed"]["codec"],
            "throughput_bytes_per_s": rows[0]["timed"]["throughput_bytes_per_s"],
            "median_bytes": statistics(medians_bytes)[0],
            "visits": rows,
        })
    value = dict(metadata, tool="aigen_parquet_write_grid", rows=features["features"],
                 input_rows=visits[strategies[0]][0]["ready"]["rows"],
                 host_quiet=host_quiet, result=result, features=features,
                 candidates=candidates,
                 protocol={"rounds": args.rounds, "margin_percent": 1,
                           "byte_budget_percent": 5.0,
                           "relmad_limit": .10, "order": "alternating paired",
                           "strategies": strategies, "live_lanes": 1,
                           "core": args.core, "variable": "write encoding and codec",
                           "load_compile_oracle_warmup_timed": False,
                           "perf_scope": "timed writer includes dictionary build, width-specialized native or scalar page encoding, Snappy compression and direct unbuffered file write/close from reusable scratch buffers; JIT compile/probe/load and read-back verification happen outside the timer"})
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({"quiet": host_quiet["verified"], "candidates": [
        {key: candidate[key] for key in
         ("strategy", "median_ns", "bytes", "relative_mad", "eligible")}
        for candidate in candidates]}))


if __name__ == "__main__":
    main()
