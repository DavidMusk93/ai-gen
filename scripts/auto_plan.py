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
from pathlib import Path

from optimization_patterns import summarize_suite
from source_identity import repository_identity

KEEP_BAND = 0.10
MARGIN = 3.0
NEXT_ROUNDS = 15
TPCH_QUERY_COUNT = 22
SUITE_TOOLS = {"compare_flow_q1", "compare_flow_q6", "compare_q6", "compare_q3",
               "compare_q4", "compare_q5", "compare_q7", "compare_q8", "compare_q10",
               "compare_q11", "compare_q12", "compare_q13", "compare_q14", "compare_q15", "compare_q17",
               "compare_q18", "compare_q19", "compare_q22", "compare_q9",
               "compare_q16", "compare_q20", "compare_q21", "compare_q2",
               "compare_parquet_q6"}
ANSWER_TOOLS = {"compare_q3": "Q3 top-10", "compare_q4": "Q4",
                "compare_q5": "Q5", "compare_q7": "Q7", "compare_q8": "Q8",
                "compare_q9": "Q9", "compare_q16": "Q16",
                "compare_q20": "Q20", "compare_q21": "Q21", "compare_q2": "Q2",
                "compare_q10": "Q10", "compare_q11": "Q11",
                "compare_q12": "Q12", "compare_q13": "Q13",
                "compare_q14": "Q14",
                "compare_q15": "Q15", "compare_q17": "Q17",
                "compare_q18": "Q18",
                "compare_q19": "Q19", "compare_q22": "Q22"}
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
TPCH_QUERIES = [f"q{number}" for number in range(1, TPCH_QUERY_COUNT + 1)]
# Why the uncovered TPC-H queries have not all landed yet: each needs an
# admitted data layout plus an independent exact oracle, not just a new loop.
TPCH_EXTENSION_CATALOG = {
    "q22": {
        "priority": 1,
        "capability": "row-local country/balance/anti-join closure plus a "
                      "seven-row country build",
        "gap": "needs derived qualification flag and customer/orders raw mirrors",
    },
    "q9": {
        "priority": 2,
        "capability": "nation-year profit grouped from build year and probe "
                      "supplier nation with exact profit atoms",
        "gap": "needs composite group key distinct from the join key",
    },
    "q16": {
        "priority": 3,
        "capability": "distinct part count by brand/type/size excluding bad "
                      "suppliers",
        "gap": "needs anti-join membership and a distinct-part count/fold shape",
    },
    "q21": {
        "priority": 4,
        "capability": "supplier late-delivery predicate with EXISTS and NOT "
                      "EXISTS correlated orders",
        "gap": "needs multi-stage presence flags and supplier output fold",
    },
    "q20": {
        "priority": 5,
        "capability": "nested part forest/quantity aggregate threshold joined "
                      "to Canadian suppliers",
        "gap": "needs a second threshold stage plus supplier attribute output",
    },
    "q2": {
        "priority": 6,
        "capability": "minimum-cost supplier per part over region/nation, type "
                      "and size with deterministic supplier attributes",
        "gap": "needs per-part argmin with tie-break or an exported winner table",
    },
}


def _safe_ratio(numerator, denominator):
    if (isinstance(numerator, (int, float)) and not isinstance(numerator, bool) and
            isinstance(denominator, (int, float)) and not isinstance(denominator, bool)
            and denominator):
        return numerator / denominator
    return None


def _hardware_model(receipt, median_ns=None):
    """Derive workload-normalized hardware metrics from auto-bench facts.

    Data collection and raw counters live in auto-bench receipts; only derived
    ratios and model interpretations are computed here in auto-plan.
    """
    aigen = receipt.get("aigen") or {}
    hardware = aigen.get("hardware") or receipt.get("hardware") or {}
    if not hardware:
        perf = receipt.get("aigen_region_perf")
        if isinstance(perf, list) and perf:
            hardware = perf[-1]
    workload = aigen.get("workload") or receipt.get("workload") or {}
    profile = receipt.get("workload_profile") or {}
    medians = receipt.get("median_ns") or {}
    if median_ns is None:
        median_ns = medians.get("aigen")
    probe_rows = workload.get("probe_rows", profile.get("rows"))
    model = {
        "status": hardware.get("status", "missing") if hardware else "missing",
        "rows": profile.get("rows"),
        "columns": profile.get("columns"),
        "column_bytes": profile.get("column_bytes"),
        "build_rows": workload.get("build_rows"),
        "probe_rows": workload.get("probe_rows"),
        "groups": workload.get("groups"),
        "joined_rows": workload.get("joined_rows"),
        "build_predicates": workload.get("build_predicates"),
        "probe_predicates": workload.get("probe_predicates"),
        "capacity": workload.get("capacity"),
        "sorted_merge": workload.get("sorted_merge"),
        "build_mask": workload.get("build_mask"),
        "skip_mask": workload.get("skip_mask"),
        "match_mask": workload.get("match_mask"),
        "probe_skip_block": workload.get("probe_skip_block"),
        "match_prefetch": workload.get("match_prefetch"),
        "carried_columns": workload.get("carried_columns"),
        "aggregates": workload.get("aggregates"),
        "build_passing_ratio": _safe_ratio(workload.get("build_attempts"),
                                           workload.get("build_rows")),
        "join_ratio": _safe_ratio(workload.get("joined_rows"),
                                  workload.get("probe_rows")),
        "groups_per_probe": _safe_ratio(workload.get("groups"),
                                        workload.get("probe_rows")),
        "ns_per_probe_row": _safe_ratio(median_ns, probe_rows),
        "cycles": hardware.get("cycles") if hardware else None,
        "instructions": hardware.get("instructions") if hardware else None,
        "branch_misses": hardware.get("branch_misses") if hardware else None,
        "cache_misses": hardware.get("cache_misses") if hardware else None,
        "cycles_per_probe_row": _safe_ratio(hardware.get("cycles"), probe_rows)
        if hardware else None,
        "instructions_per_probe_row":
            _safe_ratio(hardware.get("instructions"), probe_rows)
            if hardware else None,
        "branch_misses_per_probe_row":
            _safe_ratio(hardware.get("branch_misses"), probe_rows)
            if hardware else None,
        "cache_misses_per_probe_row":
            _safe_ratio(hardware.get("cache_misses"), probe_rows)
            if hardware else None,
        "ipc": _safe_ratio(hardware.get("instructions"), hardware.get("cycles"))
        if hardware else None,
        "effective_ghz": _safe_ratio(hardware.get("cycles"), median_ns)
        if hardware else None,
    }
    return model


def _grid_hardware_models(receipt, eligible):
    """Evaluate best per-plan candidates against their measured hardware deltas."""
    models = []
    for plan in sorted({candidate["plan"] for candidate in eligible}):
        group = sorted([candidate for candidate in eligible
                        if candidate["plan"] == plan and
                        isinstance(candidate.get("median_ns"), (int, float))],
                       key=lambda candidate: candidate["median_ns"])
        if not group:
            continue
        best = group[0]
        hardware = (best.get("hardware") or {}).get("status") == "ok"
        if not hardware:
            continue
        rows = receipt.get("rows") or (receipt.get("workload_profile") or {}).get("rows")
        model = {
            "plan": plan,
            "candidate": label(best),
            "rows": rows,
            "cycles": best["hardware"].get("cycles"),
            "instructions": best["hardware"].get("instructions"),
            "branch_misses": best["hardware"].get("branch_misses"),
            "cache_misses": best["hardware"].get("cache_misses"),
            "cycles_per_row": _safe_ratio(best["hardware"].get("cycles"), rows),
            "instructions_per_row":
                _safe_ratio(best["hardware"].get("instructions"), rows),
            "ipc": _safe_ratio(best["hardware"].get("instructions"),
                               best["hardware"].get("cycles")),
            "ns_per_row": _safe_ratio(best["median_ns"], rows),
            "effective_ghz": _safe_ratio(best["hardware"].get("cycles"),
                                         best["median_ns"]),
            "runner_up": None,
        }
        others = [candidate for candidate in group[1:]
                  if candidate.get("strategy") != best.get("strategy") and
                  (candidate.get("hardware") or {}).get("status") == "ok"]
        if others and (best["hardware"].get("cycles") or 0) > 0:
            runner = others[0]
            cycle_ratio = runner["hardware"]["cycles"] / best["hardware"]["cycles"]
            time_ratio = runner["median_ns"] / best["median_ns"]
            model["runner_up"] = {
                "candidate": label(runner),
                "cycle_ratio": cycle_ratio,
                "time_ratio": time_ratio,
                "cycle_time_residual_percent": round(
                    100.0 * (cycle_ratio - time_ratio) / time_ratio, 2)
                if time_ratio else None,
                "hardware_supports_timing": (
                    abs(cycle_ratio - time_ratio) <= 0.10 * max(1.0, time_ratio)
                ),
            }
        models.append(model)
    return models


def _extension_plan(complete_queries):
    covered = set(complete_queries)
    remaining = [query for query in TPCH_QUERIES if query not in covered]
    ordered = sorted(
        remaining,
        key=lambda query: ((TPCH_EXTENSION_CATALOG.get(query) or {}).get("priority", 999),
                           query),
    )
    catalog = {query: TPCH_EXTENSION_CATALOG[query]
               for query in ordered if query in TPCH_EXTENSION_CATALOG}
    next_query = ordered[0] if ordered else None
    return {
        "uncovered_queries": remaining,
        "next": None if next_query is None else {
            "query": next_query,
            **catalog.get(next_query, {
                "capability": "unclassified query shape",
                "gap": "needs explicit capability and oracle admission",
            }),
        },
        "capability_notes": catalog,
    }


def _suite_next_action(complete_queries, unresolved, hardware_models, patterns):
    if unresolved:
        return {"kind": "resolve_evidence",
                "reason": "suite has unresolved items; no optimization or extension is authorized"}
    # A suite receipt is a cross-engine baseline; it cannot by itself predict a
    # new kernel lever. The model reports normalized hardware facts when
    # available, and explicitly falls back to coverage extension when no
    # above-margin lever has been measured.
    measured = [model for model in hardware_models
                if model.get("cycles_per_probe_row") is not None and
                model.get("instructions_per_probe_row") is not None]
    extension = _extension_plan(complete_queries)
    if extension["next"] is not None:
        return {
            "kind": "extend_coverage",
            "query": extension["next"]["query"],
            "reason": ("no measured above-margin optimization candidate is present in "
                       "the suite hardware model; extend bounded TPC-H coverage"),
            "providers": [],
        }
    if patterns["candidate_hypotheses"]:
        providers = [model.get("scenario_id") or model.get("query") or "unknown"
                     for model in measured[:8]]
        return {"kind": "optimize_or_measure",
                "reason": "all TPC-H queries are covered; measure a falsifiable lever grid",
                "providers": providers}
    if patterns["matched_patterns"]:
        return {"kind": "terminal",
                "reason": ("all TPC-H queries are covered and no unmeasured pattern "
                           "hypothesis remains across modeled regimes"),
                "providers": []}
    providers = [model.get("scenario_id") or model.get("query") or "unknown"
                 for model in measured[:8]]
    return {"kind": "optimize_or_measure",
            "reason": "all TPC-H queries are covered; measured planes need model facts",
            "providers": providers}


def label(candidate):
    return f"{candidate['plan']}/{candidate['strategy']}/O{candidate['opt_level']}"


def spec(candidate):
    return f"{candidate['plan']}:{candidate['strategy']}:{candidate['opt_level']}"


def _receipt_checks(receipt):
    tool = receipt.get("tool")
    if tool not in SUITE_TOOLS:
        return False, [f"unsupported compare tool {tool!r}"]
    reasons = []
    ratio = receipt.get("aigen_over_duckdb")
    if not isinstance(ratio, (int, float)) or isinstance(ratio, bool) or not math.isfinite(ratio) or ratio <= 0:
        reasons.append("missing or invalid aigen_over_duckdb ratio")
    if receipt.get("eligible") is not True:
        reasons.append("receipt is not eligible")
    if (receipt.get("host_quiet") or {}).get("verified") is not True:
        reasons.append("host quiet gate is not verified")
    if receipt.get("mismatches"):
        reasons.append("receipt reports result mismatches")
    protocol = receipt.get("protocol") or {}
    threads = protocol.get("threads")
    if protocol.get("order") != "alternating paired" or \
            not isinstance(threads, int) or isinstance(threads, bool) or threads < 1:
        reasons.append("comparison protocol is not alternating-paired with a valid thread count")
    if tool in ANSWER_TOOLS:
        engine = receipt.get("engine_config") or {}
        if engine.get("duckdb_threads") != threads or engine.get("aigen_workers") != threads:
            reasons.append(f"{tool} ai-gen workers and DuckDB threads are not aligned")
        if receipt.get("answer_checked_against_duckdb") is not True:
            reasons.append(f"{ANSWER_TOOLS[tool]} answer was not checked against DuckDB")
        if receipt.get("measurement_status") != "qualified":
            reasons.append(f"{tool} measurement_status is not qualified")
    elif tool.startswith("compare_flow_") or tool == "compare_q6" or tool == "compare_parquet_q6":
        if threads != 1:
            reasons.append("flow/Q6/Parquet comparison is not single-thread")
        if protocol.get("live_lanes") != 1:
            reasons.append("comparison live_lanes is not one")
    exact = (receipt.get("answer_checked_against_duckdb") is True
             if tool in ANSWER_TOOLS else
             receipt.get("exact") is True or
             receipt.get("exact_integer_sums_counts") is True or
             receipt.get("exact_integer_sum_count") is True)
    if not exact:
        reasons.append("receipt does not declare exact result verification")
    if not isinstance(receipt.get("median_ns"), dict):
        reasons.append("missing median_ns map")
    return not reasons, reasons


def run_suite(args):
    manifest_path = Path(args.suite)
    try:
        manifest = json.loads(manifest_path.read_text())
    except (OSError, ValueError) as error:
        raise SystemExit(f"auto-plan: cannot read suite manifest: {error}")
    if not isinstance(manifest, dict) or manifest.get("schema") != 1 or \
            not isinstance(manifest.get("scenarios"), list) or not manifest["scenarios"]:
        raise SystemExit("auto-plan: suite manifest needs schema 1 and non-empty scenarios")
    requirements = manifest.get("requirements") or {}
    min_queries = int(requirements.get("min_distinct_queries", 3))
    min_scenarios = int(requirements.get("min_scenarios", 3))
    min_scales = int(requirements.get("min_scales", 1))
    current_identity = repository_identity()
    expected_digest = current_identity["repo_digest"]
    scenarios = []
    unresolved = []
    hardware_models = []
    seen_ids = set()
    lane_hashes = set()
    host_keys = set()
    for entry in manifest["scenarios"]:
        if not isinstance(entry, dict) or not entry.get("id") or not entry.get("query") or \
                not entry.get("scale") or not entry.get("compare"):
            raise SystemExit("auto-plan: each suite scenario needs id, query, scale and compare")
        scenario_id = str(entry["id"])
        if scenario_id in seen_ids:
            raise SystemExit(f"auto-plan: duplicate scenario id {scenario_id}")
        seen_ids.add(scenario_id)
        receipt_path = Path(entry["compare"])
        if not receipt_path.is_absolute():
            receipt_path = manifest_path.parent / receipt_path
        row = {
            "id": scenario_id,
            "query": str(entry["query"]),
            "scale": str(entry["scale"]),
            "complexity": entry.get("complexity", "unspecified"),
            "tpch_complete": entry.get("tpch_complete") is True,
            "receipt": str(receipt_path.relative_to(manifest_path.parent))
            if receipt_path.is_relative_to(manifest_path.parent) else str(receipt_path),
        }
        try:
            receipt = json.loads(receipt_path.read_text())
        except (OSError, ValueError) as error:
            unresolved.append({"scenario": scenario_id, "reason": f"cannot read receipt: {error}"})
            row["ok"] = False
            row["reasons"] = ["cannot read receipt"]
            scenarios.append(row)
            continue
        ok, reasons = _receipt_checks(receipt)
        digest = (receipt.get("source_identity") or {}).get("repo_digest")
        if digest != expected_digest:
            reasons.append("source repo_digest does not match current tree")
        lane_hash = receipt.get("lane_sha256")
        if lane_hash:
            lane_hashes.add(lane_hash)
        host = receipt.get("host") or {}
        host_key = (host.get("model"), host.get("logical_cpus"), host.get("kernel"))
        host_keys.add(host_key)
        receipt_threads = (receipt.get("protocol") or {}).get("threads")
        if "threads" in entry and receipt_threads != entry["threads"]:
            reasons.append(f"declared threads {entry['threads']} does not match receipt {receipt_threads}")
        affinity = host.get("affinity") or []
        if isinstance(receipt_threads, int) and not isinstance(receipt_threads, bool) \
                and receipt_threads >= 1 and len(affinity) != receipt_threads:
            reasons.append("host affinity size does not match protocol threads")
        ratio = receipt.get("aigen_over_duckdb")
        medians = receipt.get("median_ns") or {}
        hardware_model = _hardware_model(receipt, medians.get("aigen"))
        hardware_model["scenario_id"] = scenario_id
        hardware_model["query"] = str(entry["query"])
        hardware_models.append(hardware_model)
        row.update({
            "tool": receipt.get("tool"),
            "receipt_status": receipt.get("measurement_status", "receipt"),
            "repo_digest": digest,
            "ratio": ratio,
            "aigen_ns": medians.get("aigen"),
            "duckdb_ns": medians.get("duckdb"),
            "threads": receipt_threads,
            "affinity": affinity,
            "eligible": receipt.get("eligible") is True,
            "quiet": (receipt.get("host_quiet") or {}).get("verified") is True,
            "exact": (receipt.get("answer_checked_against_duckdb") is True
                      if receipt.get("tool") in ANSWER_TOOLS else
                      receipt.get("exact") is True or
                      receipt.get("exact_integer_sums_counts") is True or
                      receipt.get("exact_integer_sum_count") is True),
            "source_matches_tree": digest == expected_digest,
            "host": {"model": host.get("model"), "logical_cpus": host.get("logical_cpus"),
                     "kernel": host.get("kernel")},
            "hardware_model": hardware_model,
            "ok": ok and digest == expected_digest and not reasons,
            "reasons": reasons,
        })
        scenarios.append(row)
        if not row["ok"]:
            unresolved.append({"scenario": scenario_id, "reason": "; ".join(reasons)})
    if len(host_keys) != 1:
        unresolved.append({"scenario": "suite", "reason": "host identity differs across scenarios"})
    if len(lane_hashes) > 1:
        unresolved.append({"scenario": "suite", "reason": "jitkit lane hash differs across scenarios"})
    ratios = [row["ratio"] for row in scenarios
              if isinstance(row.get("ratio"), (int, float)) and not isinstance(row["ratio"], bool)
              and math.isfinite(row["ratio"]) and row["ratio"] > 0]
    geom = math.exp(sum(math.log(value) for value in ratios) / len(ratios)) if ratios else None
    distinct_queries = sorted({row["query"] for row in scenarios})
    distinct_scales = sorted({row["scale"] for row in scenarios})
    distinct_threads = sorted({row["threads"] for row in scenarios
                               if isinstance(row.get("threads"), int) and
                               not isinstance(row["threads"], bool)})
    complete_queries = sorted({row["query"] for row in scenarios
                               if row["tpch_complete"] and all(
                                   other["tpch_complete"] for other in scenarios
                                   if other["query"] == row["query"])})
    within = (not unresolved and len(scenarios) >= min_scenarios and
              len(distinct_queries) >= min_queries and len(distinct_scales) >= min_scales)
    general_sota = (within and len(complete_queries) >= TPCH_QUERY_COUNT and
                    len(distinct_queries) >= TPCH_QUERY_COUNT)
    reasons = []
    if unresolved:
        reasons.append(f"{len(unresolved)} unresolved suite item(s)")
    if len(complete_queries) < TPCH_QUERY_COUNT:
        reasons.append(f"complete TPC-H query coverage is {len(complete_queries)} of {TPCH_QUERY_COUNT}")
    incomplete = sorted({row["query"] for row in scenarios if not row["tpch_complete"]})
    if incomplete:
        reasons.append("scenarios with declared TPC-H boundary gaps: " + ", ".join(incomplete))
    limitations = manifest.get("limitations", [])
    if isinstance(limitations, list):
        reasons += [str(item) for item in limitations]
    if not reasons and not general_sota:
        reasons.append("general SOTA gate requires complete coverage of all 22 TPC-H queries")
    summary = {
        "scenario_count": len(scenarios),
        "distinct_queries": distinct_queries,
        "distinct_scales": distinct_scales,
        "distinct_threads": distinct_threads,
        "complete_tpch_queries": complete_queries,
        "geometric_mean_ratio": geom,
        "geometric_mean_speedup": (1.0 / geom) if geom else None,
        "best_ratio": min(ratios) if ratios else None,
        "worst_ratio": max(ratios) if ratios else None,
        "aigen_wins": sum(isinstance(row.get("ratio"), (int, float)) and
                          not isinstance(row["ratio"], bool) and row["ratio"] < 1.0
                          for row in scenarios),
    }
    extension = _extension_plan(complete_queries)
    patterns = summarize_suite(hardware_models)
    next_action = _suite_next_action(complete_queries, unresolved, hardware_models, patterns)
    plan = {
        "schema": 1,
        "tool": "auto_plan_suite",
        "manifest": manifest_path.name,
        "name": manifest.get("name", manifest_path.stem),
        "requirements": {"min_distinct_queries": min_queries,
                         "min_scenarios": min_scenarios,
                         "min_scales": min_scales},
        "source": {"expected_repo_digest": expected_digest,
                   "receipt_repo_digests": sorted({row.get("repo_digest") for row in scenarios
                                                   if row.get("repo_digest")}),
                   "matches_tree": all(row.get("source_matches_tree") for row in scenarios)},
        "host_consistent": len(host_keys) == 1,
        "scenarios": scenarios,
        "summary": summary,
        "hardware_models": hardware_models,
        "optimization_models": {
            "method": "workload-normalized perf counters; no cross-engine suite "
                      "receipt predicts an unmeasured kernel lever",
            "scenarios_with_hardware": sum(
                1 for model in hardware_models if model.get("status") == "ok"),
            "scenarios_with_workload": sum(
                1 for model in hardware_models if model.get("probe_rows") is not None),
            "above_margin_candidates": [],
        },
        "optimization_patterns": patterns,
        "coverage_extension": extension,
        "next_action": next_action,
        "unresolved": unresolved,
        "sota": {
            "within_declared_suite": within,
            "general_sota": general_sota,
            "claim": ("general-tpch-sota" if general_sota else
                      "bounded-specialized-suite" if within else "insufficient-evidence"),
            "reasons": reasons,
            "coverage": {"complete_tpch_queries": complete_queries,
                         "tpch_query_count": TPCH_QUERY_COUNT},
        },
        "decision_trail": [
            f"{len(scenarios)} scenarios, {len(distinct_queries)} distinct queries, "
            f"{len(distinct_scales)} scales",
            f"{len(unresolved)} unresolved suite items",
            f"within declared suite: {within}; general SOTA: {general_sota}",
            f"hardware models: {sum(1 for model in hardware_models if model.get('status') == 'ok')} "
            f"scenarios with counters, {sum(1 for model in hardware_models if model.get('probe_rows') is not None)} "
            f"with workload features",
            f"optimization patterns: {len(patterns['catalog'])} rules, "
            f"{len(patterns['matched_patterns'])} matched, "
            f"{len(patterns['candidate_hypotheses'])} candidate hypotheses",
            f"next action: {next_action['kind']}"
            + (f" ({next_action['query']})" if next_action.get("query") else ""),
        ],
    }
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as handle:
        json.dump(plan, handle, indent=2)
        handle.write("\n")
    print("auto-plan suite: " + plan["sota"]["claim"] + " (" + plan["name"] + ")")
    for line in plan["decision_trail"]:
        print(f"  {line}")
    for item in unresolved:
        print(f"  unresolved {item['scenario']}: {item['reason']}")
    if geom:
        print(f"  geometric mean ratio {geom:.6f}; speedup {1.0 / geom:.2f}x")
    return 0


def main():
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--receipt")
    group.add_argument("--suite", help="multi-scenario comparison manifest")
    parser.add_argument("--out", required=True)
    parser.add_argument("--keep-band", type=float, default=KEEP_BAND)
    parser.add_argument("--margin", type=float, default=None,
                        help="override the receipt's predeclared margin")
    parser.add_argument("--rounds", type=int, default=NEXT_ROUNDS)
    args = parser.parse_args()
    if args.suite:
        return run_suite(args)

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

    byte_policy = None
    if protocol.get("byte_budget_percent") is not None:
        budget = protocol["byte_budget_percent"]
        if (not isinstance(budget, (int, float)) or isinstance(budget, bool)
                or not math.isfinite(budget) or budget < 0 or budget > 100):
            raise SystemExit("auto-plan: byte_budget_percent must be in [0,100]")
        sized = [c for c in eligible
                 if isinstance(c.get("bytes"), int) and not isinstance(c.get("bytes"), bool)
                 and c["bytes"] > 0]
        if sized:
            minimum = min(c["bytes"] for c in sized)
            limit = minimum * (1.0 + budget / 100.0)
            rejected_bytes = [c for c in eligible
                              if isinstance(c.get("bytes"), int) and c["bytes"] > limit]
            if rejected_bytes:
                for candidate in rejected_bytes:
                    diagnostic.append(dict(candidate, diagnostic=True,
                                           byte_rejected=True, eligible=False))
                eligible = [c for c in eligible
                            if not (isinstance(c.get("bytes"), int) and c["bytes"] > limit)]
            byte_policy = {
                "budget_percent": budget,
                "minimum_bytes": minimum,
                "byte_limit": int(limit),
                "rejected": [label(c) for c in rejected_bytes],
            }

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
    if receipt.get("tool") in {"aigen_q6_grid", "aigen_flow_grid",
                               "aigen_flow_alloc_grid", "aigen_parquet_write_grid"}:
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
    if receipt.get("tool") == "aigen_parquet_write_grid":
        strategies = protocol.get("strategies")
        strategy_arg = f" --strategies {','.join(strategies)}" if strategies else ""
        core = protocol.get("core", 16)
        next_command = (f"python3 scripts/bench_parquet_write.py --input <dataset> "
                        f"--rounds {next_rounds}{strategy_arg} "
                        "--binary build/release/aigen_parquet_write_bench "
                        f"--core {core} --out <receipt.json>")
    if receipt.get("tool") == "aigen_flow_alloc_grid":
        query = candidates[0]["plan"].split("_flow", 1)[0]
        allocators = protocol.get("allocators")
        strategy = protocol.get("strategy", "vector")
        next_command = (f"python3 scripts/bench_flow_alloc.py --input <dataset> --query {query} "
                        f"--strategy {strategy} --rounds {next_rounds} "
                        f"--allocators {','.join(allocators)} "
                        "--binary build/release/aigen_flow_bench --core 16 --out <receipt.json>")
    hardware_models = _grid_hardware_models(receipt, eligible)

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
        "hardware_models": hardware_models,
        "hardware_validation": {
            "method": "auto-bench perf counters grouped by plan; runner-up cycle "
                      "ratio compared with measured time ratio",
            "models": hardware_models,
        },
        "byte_policy": byte_policy,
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
            f"hardware models evaluated for {len(hardware_models)} plan(s)",
            f"retry {len(retry)}, unresolved {len(unresolved)}",
            *([] if not byte_policy else
              [f"byte budget {byte_policy['budget_percent']}% over {byte_policy['minimum_bytes']} bytes rejected {len(byte_policy['rejected'])} candidate(s)"]),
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
