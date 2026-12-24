#!/usr/bin/env python3
"""Collect per-node full-chain profiles through AIGEN_REL_PROFILE_OUT.

Input cases are a JSON array under {"cases": [...]}:
  {"query": "q6", "scale": "sf2", "raw_dir": "/path/to/raw"}
The bench still verifies the generic C reference oracle before timing; the
profile output is written after the timed window and does not enter receipts.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from source_identity import repository_identity

TOOL = "aigen-fullchain-profile"
SCHEMA_VERSION = 1


def load_cases(path: Path) -> list[dict]:
    payload = json.loads(path.read_text())
    cases = payload.get("cases") if isinstance(payload, dict) else payload
    if not isinstance(cases, list) or not cases:
        raise ValueError("profile cases must be a non-empty list or {'cases': [...]}")
    seen = set()
    normalized = []
    for index, case in enumerate(cases):
        if not isinstance(case, dict):
            raise ValueError(f"case {index} is not an object")
        query = str(case.get("query", "")).lower()
        scale = str(case.get("scale", "")).lower()
        raw_dir = case.get("raw_dir")
        if not query or not scale or not raw_dir:
            raise ValueError(f"case {index} needs query, scale and raw_dir")
        key = (query, scale)
        if key in seen:
            raise ValueError(f"duplicate case {query}/{scale}")
        seen.add(key)
        normalized.append({"query": query, "scale": scale,
                           "raw_dir": str(raw_dir)})
    return normalized


def profile_case(bench: Path, case: dict, out_dir: Path) -> dict:
    query = case["query"]
    scale = case["scale"]
    profile_path = out_dir / f"profile-{query}-{scale}.json"
    output_path = out_dir / f".{query}-{scale}.tsv"
    if profile_path.exists():
        profile_path.unlink()
    env = os.environ.copy()
    env["AIGEN_REL_PROFILE_OUT"] = str(profile_path)
    result = subprocess.run(
        [str(bench), case["raw_dir"], query, str(output_path)],
        env=env, capture_output=True, text=True, check=False)
    if output_path.exists():
        output_path.unlink()
    if result.returncode != 0:
        raise RuntimeError(
            f"{query}/{scale} failed ({result.returncode}): {result.stderr.strip()}")
    if not profile_path.exists():
        raise RuntimeError(f"{query}/{scale} did not write {profile_path}")
    lines = [line for line in result.stdout.splitlines() if line.strip()]
    if not lines:
        raise RuntimeError(f"{query}/{scale} produced no benchmark JSON")
    bench_result = json.loads(lines[-1])
    profile = json.loads(profile_path.read_text())
    return {
        "query": query,
        "scale": scale,
        "raw_dir_name": Path(case["raw_dir"].rstrip("/")).name,
        "bench": bench_result,
        "profile_path": profile_path.name,
        "profile": profile,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cases", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--bench", default="build/aigen_rel_bench", type=Path)
    args = parser.parse_args()

    bench = args.bench if args.bench.is_absolute() else ROOT / args.bench
    args.out.mkdir(parents=True, exist_ok=True)
    try:
        cases = load_cases(args.cases)
    except (OSError, ValueError, json.JSONDecodeError) as error:
        sys.stderr.write(f"{error}\n")
        return 2
    if not bench.exists():
        sys.stderr.write(f"benchmark binary not found: {bench}\n")
        return 2

    collected = []
    failures = 0
    for case in cases:
        try:
            item = profile_case(bench, case, args.out)
        except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as error:
            sys.stderr.write(f"{error}\n")
            failures += 1
            continue
        collected.append(item)
        print(f"profile {case['query']}/{case['scale']}: "
              f"{item['bench'].get('elapsed_ns', 0)} ns")

    suite = {
        "tool": TOOL,
        "schema_version": SCHEMA_VERSION,
        "source_identity": repository_identity(ROOT),
        "bench": str(args.bench),
        "case_count": len(collected),
        "failure_count": failures,
        "cases": collected,
    }
    (args.out / "profile-suite.json").write_text(
        json.dumps(suite, indent=2, sort_keys=True) + "\n")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
