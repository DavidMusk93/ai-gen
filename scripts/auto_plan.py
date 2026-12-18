#!/usr/bin/env python3
"""auto-plan: read the receipts, decide what to try next, write the plan.

The direction of the next round is a function of what the last receipt measured,
and the unit of decision is the **plan**: a strategy is chosen for a query shape,
never across shapes. Comparing Q6's single aggregate against Q1's eight is not a
comparison, it is two different jobs.

Rules for one plan:

  * the winner is the fastest eligible strategy; it must lead the next *different*
    strategy by the margin, otherwise the decision is unresolved and a measured
    secondary cost (compile CPU, then object bytes) breaks the tie;
  * a candidate more than the keep band behind its plan's winner is dropped with
    the percentage that dropped it;
  * a candidate whose relMAD was above the threshold is retried, not ranked;
  * diagnostic plans (cost probes) are never ranked; their numbers feed the cost
    split that names the next target.

    python3 scripts/auto_plan.py --receipt receipt.json --out plan.json
"""

import argparse
import json
import math
import os
import sys

KEEP_BAND = 0.10
MARGIN = 3.0
NEXT_ROUNDS = 15
UNIMPLEMENTED = {
    "local_partial_vec4": "the block-local stage accumulates scalar; combining "
                          "it with the vector accumulator is the only candidate "
                          "that attacks both measured terms at once",
    "prefilter_vec4": "the compaction strategy still accumulates scalar in its "
                      "second pass; q6's winner is prefilter, so giving it vec4 "
                      "is the same lever applied once more",
    "parallel_join": "partitioned per-thread tables: the codegen supports key "
                     "partitioning, the thread harness and the merge are the "
                     "missing pieces -- the structural lever a parallel engine uses",
    "vector_probe": "8-16 probe rows per iteration with their slots resolved "
                    "together, which is the memory-level parallelism a single "
                    "lookahead cannot produce",
}


def label(candidate):
    return f"{candidate['plan']}/{candidate['strategy']}/O{candidate['opt_level']}"


def spec(candidate):
    return f"{candidate['plan']}:{candidate['strategy']}:{candidate['opt_level']}"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--receipt", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--keep-band", type=float, default=KEEP_BAND)
    parser.add_argument("--margin", type=float, default=None,
                        help="override the receipt's predeclared margin")
    parser.add_argument("--rounds", type=int, default=NEXT_ROUNDS)
    args = parser.parse_args()

    with open(args.receipt) as handle:
        receipt = json.load(handle)
    if args.margin is None:
        args.margin = (receipt.get("protocol") or {}).get("margin_percent", MARGIN)
    if not isinstance(args.margin, (int, float)) or isinstance(args.margin, bool) \
            or not math.isfinite(args.margin) or not 0 < args.margin <= 100:
        raise SystemExit("auto-plan: margin must be a finite percentage in (0,100]")
    protocol = dict(receipt.get("protocol") or {}, margin_percent=args.margin)
    candidates = receipt["candidates"]
    if receipt.get("tool") in {"aigen_join_grid", "aigen_q6_grid", "aigen_flow_grid",
                               "aigen_flow_alloc_grid"} and any(
            c.get("eligible") and (c.get("exact") is not True or
                                   c.get("timed_protocol_verified") is not True)
            for c in candidates):
        raise SystemExit("auto-plan: grid timings require exact results and verified timed protocol")
    if receipt.get("tool") == "aigen_q6_grid" and (
            (receipt.get("host_quiet") or {}).get("verified") is not True or
            any(c.get("destroy_mapping_growth") != 0 for c in candidates)):
        raise SystemExit("auto-plan: Q6 timings require a quiet host and zero mapping growth")
    if receipt.get("tool") == "aigen_flow_alloc_grid":
        if any(c.get("exact") is not True or c.get("timed_protocol_verified") is not True or
               c.get("destroy_mapping_growth") != 0 for c in candidates):
            raise SystemExit("auto-plan: flow allocator requires exact protocol and zero mappings"
                             " for every candidate")
        if protocol.get("order") != "alternating paired" or protocol.get("live_lanes") != 1:
            raise SystemExit("auto-plan: flow allocator requires alternating pairs and one live lane")
        if protocol.get("variable") != "input allocator" or not protocol.get("allocators"):
            raise SystemExit("auto-plan: flow allocator requires an allocator protocol")
        if (receipt.get("host_quiet") or {}).get("verified") is not True:
            plan = {"schema": 1, "tool": "auto_plan", "receipt": os.path.basename(args.receipt),
                    "rows": receipt.get("rows"), "protocol": protocol, "carried_forward": [],
                    "per_plan": [], "unresolved": [{"reason": "host was not quiet"}], "retry": [],
                    "decision_trail": ["unresolved: host was not quiet; no candidate ranked"]}
            os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
            with open(args.out, "w") as handle:
                json.dump(plan, handle, indent=2)
                handle.write("\n")
            print("auto-plan: unresolved: host was not quiet")
            return 0
    if receipt.get("tool") == "aigen_flow_grid":
        if any(c.get("exact") is not True or c.get("timed_protocol_verified") is not True or
               c.get("destroy_mapping_growth") != 0 for c in candidates):
            raise SystemExit("auto-plan: flow requires exact protocol and zero mappings for every candidate")
        if protocol.get("order") != "alternating paired" or protocol.get("live_lanes") != 1:
            raise SystemExit("auto-plan: flow requires alternating pairs and one live lane")
        if (receipt.get("host_quiet") or {}).get("verified") is not True:
            plan = {"schema": 1, "tool": "auto_plan", "receipt": os.path.basename(args.receipt),
                    "rows": receipt.get("rows"), "protocol": protocol, "carried_forward": [],
                    "per_plan": [], "unresolved": [{"reason": "host was not quiet"}], "retry": [],
                    "decision_trail": ["unresolved: host was not quiet; no candidate ranked"]}
            os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
            with open(args.out, "w") as handle:
                json.dump(plan, handle, indent=2)
                handle.write("\n")
            print("auto-plan: unresolved: host was not quiet")
            return 0
    diagnostic = [c for c in candidates if c.get("diagnostic")]
    eligible = [c for c in candidates if c.get("eligible")]
    unstable = [c for c in candidates
                if c.get("prepared") and not c.get("eligible")
                and not c.get("diagnostic")]
    rejected = [c for c in candidates if not c.get("prepared")]

    if not eligible:
        raise SystemExit("auto-plan: no eligible candidate to build on")

    per_plan = []
    retry = []
    unresolved = []
    for plan in sorted({c["plan"] for c in eligible}):
        group = sorted([c for c in eligible if c["plan"] == plan],
                       key=lambda c: c["median_ns"])
        best = group[0]
        keep = [c for c in group
                if c["median_ns"] <= best["median_ns"] * (1 + args.keep_band)]
        others = [c for c in keep[1:] if c["strategy"] != best["strategy"]]
        lead = (100.0 * (others[0]["median_ns"] - best["median_ns"])
                / best["median_ns"]) if others else None
        chosen = best
        resolved = True
        if lead is not None and lead < args.margin:
            tie = sorted([best, others[0]],
                         key=lambda c: (c.get("compile_cpu_ns", 0),
                                        c.get("object_bytes", 0)))
            chosen = tie[0]
            resolved = False
            unresolved.append({
                "plan": plan,
                "candidates": [label(best), label(others[0])],
                "lead_percent": round(lead, 2),
                "resolution": (f"below the {args.margin}% margin; tie broken "
                               f"by compile CPU ({tie[0].get('compile_cpu_ns')} "
                               f"vs {tie[1].get('compile_cpu_ns')} ns)"),
            })
        per_plan.append({
            "plan": plan,
            "carried_forward": label(chosen),
            "median_ns": chosen["median_ns"],
            "relative_mad": round(chosen.get("relative_mad", 0.0), 3),
            "lead_over_next_strategy_percent":
                None if lead is None else round(lead, 2),
            "resolved": resolved,
            "kept": [{"candidate": label(c), "median_ns": c["median_ns"]}
                     for c in keep],
            "dropped": [
                {"candidate": label(c),
                 "slower_percent": round(
                     100.0 * (c["median_ns"] - chosen["median_ns"])
                     / chosen["median_ns"], 2),
                 "reason": "dominated within its plan beyond the keep band"}
                for c in group if c not in keep
            ],
        })

    for candidate in unstable:
        plan_row = next((p for p in per_plan if p["plan"] == candidate["plan"]),
                        None)
        retry.append({
            "candidate": label(candidate),
            "relative_mad": round(candidate.get("relative_mad", 0.0), 3),
            "plan": candidate["plan"],
            "reason": "relMAD above the declared threshold; the median is not "
                      "yet a measurement",
        })
        if plan_row is not None:
            plan_row["resolved"] = False

    # Cost split: the probe plan isolates scan+filter+group from the same shape
    # with aggregates. Only the plan pair that exists in the receipt is used.
    cost_split = []
    rows = receipt.get("rows") or 0
    probes = {c["plan"]: c for c in diagnostic}
    full = {c["plan"]: c for c in eligible}
    if rows and "probe_scan" in probes and "q1_noavg" in full:
        probe_ns = probes["probe_scan"]["median_ns"] / rows
        full_ns = full["q1_noavg"]["median_ns"] / rows
        cost_split.append({
            "rows": rows,
            "scan_filter_group_ns_per_row": round(probe_ns, 3),
            "full_plan_ns_per_row": round(full_ns, 3),
            "aggregate_accumulation_ns_per_row": round(full_ns - probe_ns, 3),
            "share_of_full_plan_percent": round(
                100.0 * (full_ns - probe_ns) / full_ns, 1) if full_ns else None,
            "next_target": "whichever side is larger; a candidate that reduces "
                           "the dominant term is the only one worth measuring",
        })

    # The domain boundary: the same query with declared domains versus open
    # domains, compared with the *same* accumulation style on both sides. Two
    # pairwise numbers, because "hashing costs X%" is only meaningful when the
    # rest of the kernel is held constant.
    domain_split = []
    closed_by_strategy = {c["strategy"]: c for c in eligible if c["plan"] == "q1x"}
    open_by_strategy = {c["strategy"]: c for c in eligible
                        if c["plan"] == "q1x_open"}
    for closed_style, open_style in (("scalar", "hash_group"),
                                     ("vec4", "hash_vec4")):
        closed = closed_by_strategy.get(closed_style)
        opened = open_by_strategy.get(open_style)
        if not rows or closed is None or opened is None:
            continue
        closed_ns = closed["median_ns"] / rows
        open_ns = opened["median_ns"] / rows
        domain_split.append({
            "accumulation": closed_style,
            "rows": rows,
            "closed_domain_ns_per_row": round(closed_ns, 3),
            "open_domain_ns_per_row": round(open_ns, 3),
            "hashing_overhead_per_row": round(open_ns - closed_ns, 3),
            "overhead_percent": round(100.0 * (open_ns - closed_ns) / closed_ns, 1)
            if closed_ns else None,
        })

    implemented = {c["strategy"] for c in eligible}
    gaps = [{"strategy": name, "note": note}
            for name, note in UNIMPLEMENTED.items() if name not in implemented]
    if receipt.get("tool") in {"aigen_q6_grid", "aigen_flow_grid", "aigen_flow_alloc_grid"}:
        gaps = []

    # The next round must contain a comparison, not a lone candidate: for each
    # plan it carries the winner plus the best candidate from a different
    # strategy, so the margin can actually be re-checked.
    targets = []
    for entry in per_plan:
        for candidate in eligible:
            if label(candidate) == entry["carried_forward"]:
                targets.append(candidate)
                break
        winner_strategy = entry["carried_forward"].split("/")[1]
        others = sorted(
            [c for c in eligible
             if c["plan"] == entry["plan"] and c["strategy"] != winner_strategy],
            key=lambda c: c["median_ns"],
        )
        if others:
            targets.append(others[0])
    targets += [c for c in eligible if label(c) in {r["candidate"] for r in retry}]
    only = ",".join(spec(c) for c in targets)
    next_rounds = args.rounds if (unresolved or retry) else args.rounds
    next_command = ("./build/aigen_autobench <dataset> <receipt.json> "
                    f"--rounds {next_rounds} --only {only}")
    if receipt.get("tool") == "aigen_q6_grid":
        pair = "fusion" if any(c["strategy"] == "staged_generic" for c in candidates) else "native"
        next_command = ("python3 scripts/bench_q6.py --input <dataset> "
                        f"--pair {pair} --rounds {next_rounds} "
                        "--binary build/release/aigen_q6_bench --core 16 --out <receipt.json>")
    if receipt.get("tool") == "aigen_flow_grid":
        query = candidates[0]["plan"].removesuffix("_flow")
        strategies = protocol.get("strategies")
        strategy_arg = f" --strategies {','.join(strategies)}" if strategies else ""
        next_command = (f"python3 scripts/bench_flow.py --input <dataset> --query {query} "
                        f"--rounds {next_rounds}{strategy_arg} --binary build/release/aigen_flow_bench "
                        "--core 16 --out <receipt.json>")
    if receipt.get("tool") == "aigen_flow_alloc_grid":
        query = candidates[0]["plan"].split("_flow", 1)[0]
        allocators = protocol.get("allocators")
        strategy = protocol.get("strategy", "vector")
        next_command = (f"python3 scripts/bench_flow_alloc.py --input <dataset> --query {query} "
                        f"--strategy {strategy} --rounds {next_rounds} "
                        f"--allocators {','.join(allocators)} "
                        "--binary build/release/aigen_flow_bench --core 16 --out <receipt.json>")

    plan = {
        "schema": 1,
        "tool": "auto_plan",
        "receipt": os.path.basename(args.receipt),
        "rows": receipt.get("rows"),
        "protocol": protocol,
        "carried_forward": [p["carried_forward"] for p in per_plan],
        "per_plan": per_plan,
        "retry": retry,
        "unresolved": unresolved,
        "rejected": [{"candidate": label(c), "reason": c.get("rejection", "")}
                     for c in rejected],
        "diagnostics": [{"candidate": label(c), "median_ns": c["median_ns"]}
                        for c in diagnostic],
        "cost_split": cost_split,
        "domain_split": domain_split,
        "gaps": gaps,
        "next": {
            "rounds": next_rounds,
            "command": next_command,
            "reason": ("resolve decisions inside the margin and re-measure "
                       "unstable candidates with more rounds"
                       if (unresolved or retry) else
                       "confirm each plan's carried-forward strategy"),
        },
        "decision_trail": [
            f"{len(candidates)} candidates measured, {len(eligible)} eligible, "
            f"{len(unstable)} unstable, {len(rejected)} rejected, "
            f"{len(diagnostic)} diagnostic",
            f"{sum(1 for p in per_plan if p['resolved'])} of {len(per_plan)} "
            f"plans resolved",
            f"kept {sum(len(p['kept']) for p in per_plan)} candidates within "
            f"{int(args.keep_band * 100)}% of their plan's winner",
            f"dropped {sum(len(p['dropped']) for p in per_plan)} as dominated",
            f"retry {len(retry)}, unresolved {len(unresolved)}",
        ],
    }

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as handle:
        json.dump(plan, handle, indent=2)
        handle.write("\n")

    print("auto-plan: carried forward " + ", ".join(plan["carried_forward"]))
    for line in plan["decision_trail"]:
        print(f"  {line}")
    for entry in per_plan:
        for dropped in entry["dropped"]:
            print(f"  dropped {dropped['candidate']}: "
                  f"{dropped['slower_percent']}% slower than "
                  f"{entry['carried_forward']}")
    for entry in retry:
        print(f"  retry   {entry['candidate']}: relMAD {entry['relative_mad']}")
    for entry in unresolved:
        print(f"  open    {' vs '.join(entry['candidates'])}: "
              f"lead {entry['lead_percent']}% < {args.margin}%")
    for entry in cost_split:
        print(f"  split   scan+filter+group "
              f"{entry['scan_filter_group_ns_per_row']} ns/row vs full "
              f"{entry['full_plan_ns_per_row']} ns/row -> accumulation "
              f"{entry['aggregate_accumulation_ns_per_row']} ns/row "
              f"({entry['share_of_full_plan_percent']}%)")
    for entry in domain_split:
        print(f"  domain [{entry['accumulation']}] closed "
              f"{entry['closed_domain_ns_per_row']} ns/row vs open "
              f"{entry['open_domain_ns_per_row']} ns/row -> hashing "
              f"{entry['hashing_overhead_per_row']} ns/row "
              f"({entry['overhead_percent']}%)")
    for gap in gaps:
        print(f"  gap     {gap['strategy']}: {gap['note']}")
    print(f"  next: {plan['next']['command']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
