#!/usr/bin/env python3
"""Measure alternating strategy visits; delegate all choices to auto-plan."""
import argparse
import json
from pathlib import Path

from flow_protocol import FlowSession, identity, quiet, statistics


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/release/aigen_flow_bench"))
    parser.add_argument("--query", choices=("q1", "q6"), default="q1")
    parser.add_argument("--rounds", type=int, default=21)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--strategies", default="direct,masked,packed,vector",
                        help="comma-separated accumulator strategies")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 3 <= args.rounds <= 101 or not args.rounds % 2:
        raise SystemExit("flow grid needs 3..101 odd rounds")
    strategies = args.strategies.split(",")
    if (len(strategies) < 2 or len(set(strategies)) != len(strategies) or
            any(s not in {"direct", "masked", "packed", "vector"} for s in strategies)):
        raise SystemExit("flow grid needs two or more distinct direct/masked/packed/vector strategies")
    binary = args.binary.resolve()
    metadata = identity(binary, args.input, args.core)
    before = quiet(args.core)
    visits = {strategy: [] for strategy in strategies}
    result = None
    for index in range(args.rounds):
        shift = index % len(strategies)
        order = strategies[shift:] + strategies[:shift]
        for strategy in order:
            session = FlowSession(binary, args.input, args.query, strategy, args.core)
            try:
                timed = session.run()
                ready = session.ready
                if result is None:
                    result = {"sums": ready["sums"], "means": ready["means"]}
                if (ready["sums"], ready["means"]) != (result["sums"], result["means"]):
                    raise RuntimeError("flow strategies disagree before timing")
                visits[strategy].append({"ready": ready, "timed": timed, "closed": session.close()})
            except BaseException:
                session.abort()
                raise
    after = quiet(args.core)
    host_quiet = {"before": before, "after": after, "verified": before["quiet"] and after["quiet"]}
    candidates = []
    for strategy, rows in visits.items():
        samples = [r["timed"]["elapsed_ns"] for r in rows]
        middle, mad = statistics(samples)
        hashes = {r["ready"]["object_hash"] for r in rows}
        if len(hashes) != 1:
            raise RuntimeError("flow object identity changed between visits")
        candidates.append({"plan": args.query + "_flow", "strategy": strategy, "opt_level": 3,
                           "prepared": True, "exact": True, "timed_protocol_verified": True,
                           "destroy_mapping_growth": 0, "eligible": mad <= .10 and host_quiet["verified"],
                           "median_ns": middle, "relative_mad": mad, "samples_ns": samples,
                           "compile_cpu_ns": statistics([r["ready"]["compile_cpu_ns"] for r in rows])[0],
                           "object_bytes": rows[0]["ready"]["object_bytes"], "object_hash": hashes.pop(),
                           "target": {k: rows[0]["ready"][k] for k in ("cpu", "triple", "features")},
                           "visits": rows})
    value = dict(metadata, tool="aigen_flow_grid", rows=visits[strategies[0]][0]["ready"]["rows"],
                 host_quiet=host_quiet, result=result, candidates=candidates,
                 protocol={"rounds": args.rounds, "margin_percent": 1, "relmad_limit": .10,
                           "order": "alternating paired", "strategies": strategies,
                           "live_lanes": 1, "batch_rows": 2048,
                           "variable": "accumulator strategy", "native": True,
                           "compile_oracle_warmup_timed": False,
                           "perf_scope": "task user execution including batch orchestration and mean finalization"})
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({"quiet": host_quiet["verified"], "candidates": [
        {k: c[k] for k in ("strategy", "median_ns", "relative_mad", "eligible")} for c in candidates]}))


if __name__ == "__main__":
    main()
