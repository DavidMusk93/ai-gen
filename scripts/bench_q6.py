#!/usr/bin/env python3
"""Run one alternating Q6 grid; preserve raw samples, attach host and identity."""
import argparse
import json
import os
import subprocess
from pathlib import Path

from q6_protocol import identity, quiet


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/aigen_q6_bench"))
    parser.add_argument("--pair", choices=("fusion", "native"), required=True)
    parser.add_argument("--rounds", type=int, default=21)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    metadata = identity(binary, args.input, args.core)
    before = quiet(args.core)
    result = subprocess.run([str(binary), str(args.input), args.pair, str(args.rounds)],
                            check=True, text=True, capture_output=True,
                            preexec_fn=lambda: os.sched_setaffinity(0, {args.core}))
    after = quiet(args.core)
    value = json.loads(result.stdout)
    value.update(metadata)
    value["host_quiet"] = {"before": before, "after": after,
                           "verified": before["quiet"] and after["quiet"]}
    for candidate in value["candidates"]:
        candidate["eligible"] = candidate["eligible"] and value["host_quiet"]["verified"]
    value["measurement_stderr"] = result.stderr
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({"quiet": value["host_quiet"]["verified"],
                      "candidates": [{"strategy": c["strategy"], "median_ns": c["median_ns"],
                                      "relative_mad": c["relative_mad"], "eligible": c["eligible"]}
                                     for c in value["candidates"]]}))


if __name__ == "__main__":
    main()
