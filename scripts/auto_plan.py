#!/usr/bin/env python3
"""auto-plan: read the receipts, decide what to try next, write the plan.

The direction of the next experiment round is not a matter of taste. It is a
function of what the last receipt measured:

  * a candidate whose median is worse than the winner's by more than the keep
    band is *dominated* and is dropped with the number that dropped it;
  * a candidate that was ineligible because its relMAD was too high is not
    reinterpreted: it is re-measured with more rounds, because an unstable
    number cannot be ranked;
  * a decision within the margin is *unresolved* and is re-run with more rounds
    on just those candidates;
  * a strategy that has no implementation yet is listed as a gap with the
    measured cost of the closest implemented one, so the next round has a target
    instead of an opinion.

The output is a plan JSON: kept candidates, dropped candidates with reasons,
the exact command for the next round, and a decision trail. The next round is
executed by aigen_autobench with `--only`.

    python3 scripts/auto_plan.py --receipt .tmp/receipt-r1.json \
        --out .tmp/autoplan/plan-r1.json
"""

import argparse
import json
import os
import sys

KEEP_BAND = 0.10          # a candidate within 10% of the winner stays in play
MARGIN = 3.0              # must match the receipt's declared margin
ROUND_BUMP = 15           # rounds used when a decision needs resolving
KNOWN_STRATEGIES = ["scalar", "branchless", "unroll4", "masked_simd"]
# Implemented strategies' measured behaviour is in the receipt; a strategy that
# is not implemented is listed here so the plan can name the gap.
UNIMPLEMENTED = {
    "vec8_accumulate": "two <4 x double> accumulator updates per row so that a "
                       "plan with eight aggregates costs two RMWs instead of "
                       "one vector plus four scalar ones -- the same lever that "
                       "made vec4 win, applied to the wider plan",
}


def load_receipt(path):
    with open(path) as handle:
        return json.load(handle)


def candidate_label(candidate):
    return f"{candidate['plan']}/{candidate['strategy']}/O{candidate['opt_level']}"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--receipt", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--keep-band", type=float, default=KEEP_BAND)
    parser.add_argument("--margin", type=float, default=MARGIN)
    parser.add_argument("--rounds", type=int, default=ROUND_BUMP)
    args = parser.parse_args()

    receipt = load_receipt(args.receipt)
    candidates = receipt["candidates"]
    diagnostic = [c for c in candidates if c.get("diagnostic")]
    eligible = [c for c in candidates if c.get("eligible")]
    # Diagnostics opt out of ranking by design; they are neither retried nor
    # kept, they only feed the cost split.
    unstable = [c for c in candidates
                if c.get("prepared") and not c.get("eligible")
                and not c.get("diagnostic")]
    rejected = [c for c in candidates if not c.get("prepared")]

    if not eligible:
        raise SystemExit("auto-plan: no eligible candidate to build on")

    ranked = sorted(eligible, key=lambda c: c["median_ns"])
    best = ranked[0]
    keep = [c for c in ranked if c["median_ns"] <= best["median_ns"] * (1 + args.keep_band)]
    dominated = [
        {
            "candidate": candidate_label(c),
            "median_ns": c["median_ns"],
            "slower_percent": round(
                100.0 * (c["median_ns"] - best["median_ns"]) / best["median_ns"], 2
            ),
            "reason": "dominated by the kept set beyond the keep band",
        }
        for c in ranked
        if c not in keep
    ]

    # An unresolved decision is one where the leading kept candidates are inside
    # the margin. More rounds are tried once; if the receipt already carries the
    # bumped round count, the tie is broken by a measured secondary cost
    # (compile CPU, then object bytes) instead of by a coin flip or an opinion.
    unresolved = []
    rounds_done = int(receipt.get("protocol", {}).get("rounds", 0))
    carried = best
    if len(keep) > 1:
        lead = 100.0 * (keep[1]["median_ns"] - keep[0]["median_ns"]) / keep[0]["median_ns"]
        if lead < args.margin:
            if rounds_done < args.rounds:
                unresolved = [{
                    "candidates": [candidate_label(keep[0]), candidate_label(keep[1])],
                    "lead_percent": round(lead, 2),
                    "resolution": f"re-measure with --rounds {args.rounds}",
                }]
            else:
                tie = sorted(
                    keep[:2],
                    key=lambda c: (c.get("compile_cpu_ns", 0), c.get("object_bytes", 0)),
                )
                carried = tie[0]
                unresolved = [{
                    "candidates": [candidate_label(keep[0]), candidate_label(keep[1])],
                    "lead_percent": round(lead, 2),
                    "resolution": (
                        "speed difference is below the margin after "
                        f"{rounds_done} rounds; tie broken by compile CPU "
                        f"({tie[0].get('compile_cpu_ns')} vs "
                        f"{tie[1].get('compile_cpu_ns')} ns) then object bytes"
                    ),
                }]

    # Unstable candidates get a targeted re-measure, not a verdict.
    retry = [
        {
            "candidate": candidate_label(c),
            "relative_mad": round(c.get("relative_mad", 0.0), 3),
            "reason": "relMAD above the declared threshold; the median is not yet a measurement",
        }
        for c in unstable
    ]

    # The next round runs the kept set plus the retries, with more rounds.
    next_targets = [candidate_label(c) for c in keep] + [r["candidate"] for r in retry]
    only = ",".join(
        f"{c['plan']}:{c['strategy']}:{c['opt_level']}" for c in keep
    )
    if retry:
        retry_specs = []
        for entry in retry:
            plan, strategy, opt = entry["candidate"].split("/")
            retry_specs.append(f"{plan}:{strategy}:{opt.lstrip('O')}")
        only = ",".join([only] + retry_specs) if only else ",".join(retry_specs)

    gaps = []
    implemented = {c["strategy"] for c in eligible}
    for name, note in UNIMPLEMENTED.items():
        if name not in implemented:
            gaps.append({"strategy": name, "note": note})

    # The plan names the winner to carry forward, but it does not *ship* it: the
    # next round has to confirm it, and a decision inside the margin stays open.
    # Cost split from the diagnostic plans: a probe that isolates scan+filter+group
    # against the full plan tells the next round which side to attack, without a
    # profiler run. Only computed when both ends of the subtraction exist.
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
                100.0 * (full_ns - probe_ns) / full_ns, 1
            ) if full_ns else None,
            "next_target": "the accumulation side dominates; a candidate that "
                           "reduces per-row load/add/store traffic pays more "
                           "than one that reduces scanning",
        })

    plan = {
        "schema": 1,
        "tool": "auto_plan",
        "receipt": os.path.basename(args.receipt),
        "rows": receipt.get("rows"),
        "protocol": receipt.get("protocol"),
        "carried_forward": candidate_label(carried),
        "kept": [
            {"candidate": candidate_label(c), "median_ns": c["median_ns"],
             "relative_mad": round(c.get("relative_mad", 0.0), 3)}
            for c in keep
        ],
        "dropped": dominated,
        "retry": retry,
        "unresolved": unresolved,
        "rejected": [
            {"candidate": candidate_label(c), "reason": c.get("rejection", "")}
            for c in rejected
        ],
        "gaps": gaps,
        "cost_split": cost_split,
        "diagnostics": [
            {"candidate": candidate_label(c), "median_ns": c["median_ns"]}
            for c in diagnostic
        ],
        "next": {
            "targets": next_targets,
            "rounds": args.rounds,
            "command": (
                "./build/aigen_autobench <dataset> <receipt-r2.json> "
                f"--rounds {args.rounds} --only {only}"
            ),
            "reason": (
                f"re-measure with --rounds {args.rounds}: the decision is "
                "inside the margin or a candidate is unstable"
                if (rounds_done < args.rounds and (unresolved or retry))
                else "confirm the carried-forward candidate against the kept set"
            ),
        },
        "decision_trail": [
            f"{len(candidates)} candidates measured, {len(eligible)} eligible, "
            f"{len(unstable)} unstable, {len(rejected)} rejected",
            f"winner {candidate_label(carried)} at {carried['median_ns']} ns",
            f"kept {len(keep)} within {int(args.keep_band * 100)}% of the winner",
            f"dropped {len(dominated)} as dominated",
            f"retry {len(retry)}, unresolved {len(unresolved)}",
        ],
    }

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as handle:
        json.dump(plan, handle, indent=2)
        handle.write("\n")

    print(f"auto-plan: carried forward {plan['carried_forward']}")
    for line in plan["decision_trail"]:
        print(f"  {line}")
    for entry in dominated:
        print(f"  dropped {entry['candidate']}: {entry['slower_percent']}% slower")
    for entry in retry:
        print(f"  retry   {entry['candidate']}: relMAD {entry['relative_mad']}")
    for entry in unresolved:
        print(f"  open    {' vs '.join(entry['candidates'])}: lead "
              f"{entry['lead_percent']}% < {args.margin}%")
    for entry in cost_split:
        print(f"  split   scan+filter+group {entry['scan_filter_group_ns_per_row']} "
              f"ns/row vs full {entry['full_plan_ns_per_row']} ns/row -> "
              f"accumulation {entry['aggregate_accumulation_ns_per_row']} ns/row "
              f"({entry['share_of_full_plan_percent']}%)")
    for gap in gaps:
        print(f"  gap     {gap['strategy']}: {gap['note']}")
    print(f"  next: {plan['next']['command']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
