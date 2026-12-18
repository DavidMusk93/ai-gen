#!/usr/bin/env python3
"""Pair input allocator visits and leave every choice to auto-plan."""
import argparse
import json
from pathlib import Path

from flow_protocol import FlowSession, identity, quiet, statistics

ALLOCATORS = ("fread64", "mmap_ro", "staging64", "fread_huge", "staging_huge", "buddy")
METRICS = ("load", "startup", "query", "e2e")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=Path("build/release/aigen_flow_bench"))
    parser.add_argument("--query", choices=("q1", "q6"), default="q1")
    parser.add_argument("--strategy", choices=("direct", "masked", "packed", "vector"),
                        default="vector")
    parser.add_argument("--rounds", type=int, default=21)
    parser.add_argument("--core", type=int, default=16)
    parser.add_argument("--allocators", default=",".join(ALLOCATORS))
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 3 <= args.rounds <= 101 or not args.rounds % 2:
        raise SystemExit("flow allocator grid needs 3..101 odd rounds")
    allocators = args.allocators.split(",")
    if (len(allocators) < 2 or len(set(allocators)) != len(allocators) or
            any(a not in ALLOCATORS for a in allocators)):
        raise SystemExit("flow allocator grid needs two or more distinct known allocators")
    binary = args.binary.resolve()
    metadata = identity(binary, args.input, args.core)
    before = quiet(args.core)
    visits = {allocator: [] for allocator in allocators}
    result = None
    for index in range(args.rounds):
        shift = index % len(allocators)
        order = allocators[shift:] + allocators[:shift]
        for allocator in order:
            session = FlowSession(binary, args.input, args.query, args.strategy,
                                  args.core, allocator)
            try:
                ready = session.ready
                if ready.get("allocator") != allocator:
                    raise RuntimeError("flow lane did not report the requested allocator")
                memory = session.memory()
                timed = session.run()
                if result is None:
                    result = {"sums": ready["sums"], "means": ready["means"]}
                if ((ready["sums"], ready["means"]) != (result["sums"], result["means"]) or
                        (timed["sums"], timed["means"]) != (result["sums"], result["means"])):
                    raise RuntimeError("flow allocator results disagree before timing")
                closed = session.close()
                visits[allocator].append({"ready": ready, "memory": memory,
                                          "timed": timed, "closed": closed})
            except BaseException:
                session.abort()
                raise
    after = quiet(args.core)
    host_quiet = {"before": before, "after": after, "verified": before["quiet"] and after["quiet"]}
    values = {
        "load": lambda row: row["ready"]["input_load_ns"],
        "startup": lambda row: row["ready"]["startup_wall_ns"],
        "query": lambda row: row["timed"]["elapsed_ns"],
        "e2e": lambda row: row["ready"]["input_load_ns"] + row["timed"]["elapsed_ns"],
    }
    memory_keys = ("rss_bytes", "rssanon_bytes", "rssfile_bytes", "rssshmem_bytes",
                   "vmrss_bytes", "vmhwm_bytes", "pss_bytes", "anonhugepages_bytes")
    summary = {}
    candidates = []
    for allocator, rows in visits.items():
        hashes = {row["ready"]["object_hash"] for row in rows}
        if len(hashes) != 1:
            raise RuntimeError("flow object identity changed between allocator visits")
        object_hash = hashes.pop()
        summary[allocator] = {
            "metrics": {},
            "memory_median_bytes": {
                key: statistics([row["memory"].get(key, 0) for row in rows])[0]
                for key in memory_keys
            },
            "memory_relative_mad": {
                key: statistics([row["memory"].get(key, 0) for row in rows])[1]
                for key in memory_keys
            },
        }
        for metric in METRICS:
            samples = [values[metric](row) for row in rows]
            middle, mad = statistics(samples)
            summary[allocator]["metrics"][metric] = {
                "median_ns": middle, "relative_mad": mad, "samples_ns": samples,
            }
            candidates.append({
                "plan": f"{args.query}_flow_{metric}",
                "strategy": allocator,
                "allocator": allocator,
                "opt_level": 3,
                "prepared": True,
                "exact": True,
                "timed_protocol_verified": True,
                "destroy_mapping_growth": 0,
                "eligible": mad <= .10 and host_quiet["verified"],
                "median_ns": middle,
                "relative_mad": mad,
                "samples_ns": samples,
                "compile_cpu_ns": statistics([row["ready"]["compile_cpu_ns"] for row in rows])[0],
                "object_bytes": rows[0]["ready"]["object_bytes"],
                "object_hash": object_hash,
                "target": {k: rows[0]["ready"][k] for k in ("cpu", "triple", "features")},
            })
    value = dict(metadata, tool="aigen_flow_alloc_grid",
                 rows=visits[allocators[0]][0]["ready"]["rows"],
                 host_quiet=host_quiet, result=result,
                 allocator_summary=summary, candidates=candidates, visits=visits,
                 protocol={"rounds": args.rounds, "margin_percent": 1,
                           "relmad_limit": .10, "order": "alternating paired",
                           "allocators": allocators, "query": args.query,
                           "strategy": args.strategy, "live_lanes": 1,
                           "batch_rows": 2048, "variable": "input allocator",
                           "native": True, "compile_oracle_warmup_timed": False,
                           "perf_scope": "load, startup and query recorded separately; "
                                        "one timed query per live lane after warmup"})
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(value, indent=2) + "\n")
    print(json.dumps({"quiet": host_quiet["verified"], "allocators": [
        {"allocator": allocator, "metrics": {
            metric: {"median_ns": row["median_ns"], "relative_mad": row["relative_mad"],
                     "eligible": next(c["eligible"] for c in candidates
                                      if c["strategy"] == allocator and
                                      c["plan"] == f"{args.query}_flow_{metric}")}
            for metric, row in summary[allocator]["metrics"].items()}}
        for allocator in allocators]}))


if __name__ == "__main__":
    main()
