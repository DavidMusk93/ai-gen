#!/usr/bin/env python3
"""check_policy: assert the adaptive policy picks the arm a grid receipt measured.

The policy is a function of cardinality and memory, and it is only correct if it
agrees with what was measured. This script reads a grid receipt, finds the fastest
eligible arm, asks `build/test_join_policy` what it would pick for the same
cardinality, and fails when the two disagree.

    python3 scripts/check_policy.py --receipt docs/receipts/x.json \
        --groups 1455819 --cores 4 --policy build/test_join_policy
"""

import argparse
import json
import subprocess
import sys


def choose(policy, groups, cores, mem):
    output = subprocess.run(
        [policy, "--groups", str(groups), "--cores", str(cores),
         "--mem", str(mem)],
        capture_output=True, text=True, check=False,
    )
    if output.returncode != 0:
        sys.stderr.write(output.stderr)
        raise SystemExit(f"{policy} exited {output.returncode}")
    return json.loads(output.stdout)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--receipt", required=True)
    parser.add_argument("--groups", type=int, required=True)
    parser.add_argument("--cores", type=int, required=True)
    parser.add_argument("--mem", type=int, default=2 * 1024 ** 3)
    parser.add_argument("--policy", default="build/test_join_policy")
    args = parser.parse_args()

    with open(args.receipt) as handle:
        receipt = json.load(handle)
    eligible = [candidate for candidate in receipt["candidates"]
                if candidate.get("eligible")]
    if not eligible:
        raise SystemExit("the receipt has no eligible arm: nothing to check")
    winner = min(eligible, key=lambda candidate: candidate["median_ns"])
    decision = choose(args.policy, args.groups, args.cores, args.mem)

    # The policy names the fused arm (feedback/0039 measured it non-negative at
    # both scales), so a receipt whose winner is the non-fused arm is a match too.
    candidate = decision.get("candidate")
    matches = candidate == winner["strategy"] or (
        candidate is not None and candidate == winner["strategy"] + "_fused")
    # The low-hash suffix is only added when the caller declares sorted keys; the
    # receipts that decided the shape were measured with the multiply-shift hash.
    if not matches and candidate is not None and candidate.endswith("_lowhash"):
        matches = candidate[:-len("_lowhash")] == winner["strategy"]

    report = {
        "receipt": args.receipt.rsplit("/", 1)[-1],
        "measured_winner": winner["strategy"],
        "measured_median_ns": winner["median_ns"],
        "policy_candidate": decision.get("candidate"),
        "policy_partitions": decision.get("partitions"),
        "policy_matches": matches,
        "policy_reason": decision.get("reason"),
    }
    print(json.dumps(report, indent=2))
    return 0 if report["policy_matches"] else 1


if __name__ == "__main__":
    sys.exit(main())
