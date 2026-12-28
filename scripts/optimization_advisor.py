#!/usr/bin/env python3
"""Small learned optimization advisor trained from aigen optimization history.

The advisor consumes a scenario (a full-chain profile suite, a single profile
case, or an explicit feature dict) and ranks generic levers from a catalog.  It
is a data tool: it is not part of the measured engine or receipt path.

Model: six independent bilinear ridge heads over normalized scenario features
and lever capability vectors.  Training uses committed profile suites under
docs/receipts/fullchain-opt-*; the holdout wave is excluded from model fitting
so `regress` is an honest temporal check.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import sys
from pathlib import Path

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
os.environ.setdefault("OMP_NUM_THREADS", "1")
os.environ.setdefault("MKL_NUM_THREADS", "1")

ROOT = Path(__file__).resolve().parents[1]
MODEL_DIR = ROOT / "docs/models/optimization-advisor"
RECEIPTS = ROOT / "docs/receipts"

FEATURES = [
    "scan_share",
    "filter_share",
    "join_share",
    "group_share",
    "topn_share",
    "compile_share",
    "scan_lazy_share",
    "scan_raw_share",
    "filter_host_share",
    "filter_string_share",
    "join_host_share",
    "group_host_share",
    "group_sorted_share",
    "log_rows_norm",
    "scan_efficiency",
    "filter_efficiency",
    "join_efficiency",
    "group_efficiency",
    "profile_available",
    "domain_flow",
    "domain_parquet",
    "domain_join",
    "domain_codegen",
    "domain_fidx",
    "domain_pidx",
    "index_build_share",
    "index_query_share",
    "index_bytes_ratio",
    "index_candidate_ratio",
    "index_block_skip_ratio",
]

ACTION_DIMS = [
    "target_scan",
    "target_filter",
    "target_join",
    "target_group",
    "host_kernel",
    "generated_codegen",
    "simd",
    "branchless",
    "sparse_bitmap",
    "lazy_defer",
    "state_locality",
    "memory_increase",
    "compile_reduction",
    "string_specialized",
    "raw_domain",
    "target_io",
    "parallelism",
    "prefetch",
    "projection_pruning",
    "domain_specialization",
    "encoding_policy",
    "reuse_cache",
    "target_index_build",
    "target_index_query",
    "index_block_skip",
    "index_encoding",
    "index_layout",
    "capability_reuse",
]

HEADS = ["total_exec", "scan", "filter", "join", "group", "compile"]
KIND_NAMES = {0: "scan", 1: "filter", 3: "join", 4: "group"}
TARGET_WEIGHTS = {
    "total_exec": 1.0,
    "scan": 0.55,
    "filter": 0.55,
    "join": 0.55,
    "group": 0.55,
    "compile": 0.35,
}
TRAIN_CLIP = 60.0
DEFAULT_LAMBDA = 100.0
PRIOR_CLIP = 30.0
PRIOR_LAMBDA = 10.0
PRIOR_WEIGHT = 1.0
PRIOR_FEATURES = [
    "profile_available",
    "domain_flow",
    "domain_parquet",
    "domain_join",
    "domain_codegen",
    "log_rows_norm",
]


def _load_json(path):
    return json.loads(Path(path).read_text())


def _suite_rows(suite):
    rows = []
    compile_ns = 0
    execute_ns = 0
    for case in suite.get("cases", []):
        profile = case.get("profile", {})
        bench = case.get("bench", {})
        rows.extend(profile.get("nodes", []))
        compile_ns += int(profile.get("compile_ns", bench.get("compile_ns", 0)))
        execute_ns += int(profile.get("execute_ns", bench.get("execute_ns", 0)))
    return rows, compile_ns, execute_ns


def summarize_nodes(nodes, compile_ns, execute_ns):
    """Normalize node facts into the generic scenario feature vector."""
    elapsed_by_kind = {}
    total = 0
    max_rows = 0
    scan_lazy = 0
    scan_raw = 0
    filter_host = 0
    filter_string = 0
    join_host = 0
    group_host = 0
    group_sorted = 0
    for node in nodes:
        kind = int(node.get("kind", -1))
        elapsed = int(node.get("elapsed_ns", 0))
        total += elapsed
        elapsed_by_kind[kind] = elapsed_by_kind.get(kind, 0) + elapsed
        for key in ("input_rows", "output_rows", "build_rows", "probe_rows"):
            max_rows = max(max_rows, int(node.get(key, 0)))
        if kind == 0:
            if int(node.get("lazy", 0)):
                scan_lazy += elapsed
            if int(node.get("raw_predicate", 0)):
                scan_raw += elapsed
        elif kind == 1:
            if int(node.get("filter_host_range", 0)) or int(
                    node.get("filter_host_compare_simd", 0)):
                filter_host += elapsed
            if int(node.get("string_short_circuit", 0)):
                filter_string += elapsed
        elif kind == 3:
            if int(node.get("join_host_probe", 0)) or int(
                    node.get("join_domain", 0)):
                join_host += elapsed
        elif kind == 4:
            if int(node.get("group_host", 0)) or int(
                    node.get("group_domain", 0)):
                group_host += elapsed
            if int(node.get("mode", 0)) == 1:
                group_sorted += elapsed
    if total <= 0:
        total = max(int(execute_ns), 1)
    denom_total = max(int(compile_ns) + int(execute_ns), 1)
    scan_ms = elapsed_by_kind.get(0, 0)
    filter_ms = elapsed_by_kind.get(1, 0)
    join_ms = elapsed_by_kind.get(3, 0)
    group_ms = elapsed_by_kind.get(4, 0)
    rows_m = max_rows / 1e6 if max_rows else 0.0
    def _eff(ms):
        return math.log10(1.0 + (ms / rows_m if rows_m else 0.0)) / 3.0
    return {
        "scan_share": elapsed_by_kind.get(0, 0) / total,
        "filter_share": elapsed_by_kind.get(1, 0) / total,
        "join_share": elapsed_by_kind.get(3, 0) / total,
        "group_share": elapsed_by_kind.get(4, 0) / total,
        "topn_share": elapsed_by_kind.get(5, 0) / total,
        "compile_share": int(compile_ns) / denom_total,
        "scan_lazy_share": scan_lazy / scan_ms if scan_ms else 0.0,
        "scan_raw_share": scan_raw / scan_ms if scan_ms else 0.0,
        "filter_host_share": filter_host / filter_ms if filter_ms else 0.0,
        "filter_string_share": filter_string / filter_ms if filter_ms else 0.0,
        "join_host_share": join_host / join_ms if join_ms else 0.0,
        "group_host_share": group_host / group_ms if group_ms else 0.0,
        "group_sorted_share": group_sorted / group_ms if group_ms else 0.0,
        "log_rows_norm": math.log10(max_rows + 1.0) / 7.0,
        "scan_efficiency": _eff(scan_ms / 1e6),
        "filter_efficiency": _eff(filter_ms / 1e6),
        "join_efficiency": _eff(join_ms / 1e6),
        "group_efficiency": _eff(group_ms / 1e6),
        "profile_available": 1.0,
        "domain_flow": 0.0,
        "domain_parquet": 0.0,
        "domain_join": 0.0,
        "domain_codegen": 0.0,
        "domain_fidx": 0.0,
        "domain_pidx": 0.0,
        "index_build_share": 0.0,
        "index_query_share": 0.0,
        "index_bytes_ratio": 0.0,
        "index_candidate_ratio": 0.0,
        "index_block_skip_ratio": 0.0,
    }


def scenario_features(data):
    """Extract the feature dict from suite, case/profile, or explicit features."""
    if isinstance(data, dict) and isinstance(data.get("features"), dict):
        raw = data["features"]
    elif isinstance(data, dict) and isinstance(data.get("cases"), list):
        nodes, compile_ns, execute_ns = _suite_rows(data)
        raw = summarize_nodes(nodes, compile_ns, execute_ns)
    elif isinstance(data, dict) and isinstance(data.get("profile"), dict):
        profile = data["profile"]
        bench = data.get("bench", {})
        raw = summarize_nodes(profile.get("nodes", []),
                              profile.get("compile_ns",
                                          bench.get("compile_ns", 0)),
                              profile.get("execute_ns",
                                          bench.get("execute_ns", 0)))
    elif isinstance(data, dict) and isinstance(data.get("nodes"), list):
        raw = summarize_nodes(data.get("nodes", []),
                              data.get("compile_ns", 0),
                              data.get("execute_ns", 0))
    elif isinstance(data, dict):
        raw = data
        domain = str(data.get("domain", "")).lower()
        if domain in ("fidx", "pidx") or any(
                key in data for key in ("index_bytes", "query_ns", "build_ns",
                                         "blocks_seen", "blocks_skipped")):
            rows = (data.get("rows") or data.get("documents")
                    or data.get("corpus_rows") or 0)
            build_ns = float(data.get("build_ns", 0) or 0)
            query_ns = float(data.get("query_ns", 0) or 0)
            total_idx = build_ns + query_ns
            index_bytes = float(data.get("index_bytes", 0) or 0)
            corpus_bytes = float(data.get("corpus_bytes", 0) or 0)
            blocks_seen = float(data.get("blocks_seen", 0) or 0)
            blocks_skipped = float(data.get("blocks_skipped", 0) or 0)
            candidates = float(data.get("candidate_rows", 0) or 0)
            raw = {
                "profile_available": 0.0,
                "domain_fidx": 1.0 if domain == "fidx" else 0.0,
                "domain_pidx": 1.0 if domain == "pidx" else 0.0,
                "log_rows_norm": math.log10(float(rows) + 1.0) / 7.0,
                "index_build_share": (build_ns / total_idx) if total_idx > 0 else 0.0,
                "index_query_share": (query_ns / total_idx) if total_idx > 0 else 0.0,
                "index_bytes_ratio": (index_bytes / corpus_bytes
                                      if corpus_bytes > 0 else 0.0),
                "index_candidate_ratio": (candidates / float(rows)
                                          if rows and candidates else 0.0),
                "index_block_skip_ratio": (
                    blocks_skipped / (blocks_seen + blocks_skipped)
                    if blocks_seen + blocks_skipped > 0 else 0.0),
            }
    else:
        raise ValueError("scenario must be a JSON object")
    return {name: float(raw.get(name, 0.0) or 0.0) for name in FEATURES}


def suite_cases(suite):
    return {str(case.get("query")): case for case in suite.get("cases", [])}


def kind_ms(case, kind):
    profile = case.get("profile", {})
    return sum(int(node.get("elapsed_ns", 0))
               for node in profile.get("nodes", [])
               if int(node.get("kind", -1)) == kind) / 1e6


def case_exec_ms(case):
    bench = case.get("bench", {})
    profile = case.get("profile", {})
    return int(profile.get("execute_ns", bench.get("execute_ns", 0))) / 1e6


def case_compile_ms(case):
    bench = case.get("bench", {})
    profile = case.get("profile", {})
    return int(profile.get("compile_ns", bench.get("compile_ns", 0))) / 1e6


def build_dataset():
    specs = _load_json(MODEL_DIR / "waves.json")
    levers_doc = _load_json(MODEL_DIR / "levers.json")
    levers = levers_doc["levers"]
    rows = []
    for wave in specs["waves"]:
        wid = wave["id"]
        lever_id = wave["lever"]
        if lever_id not in levers:
            raise ValueError("unknown lever " + lever_id)
        before = _load_json(RECEIPTS / wave["before_suite"] / "profile-suite.json")
        after = _load_json(RECEIPTS / wave["after_suite"] / "profile-suite.json")
        before_cases = suite_cases(before)
        after_cases = suite_cases(after)
        split = wave["split"]
        wave_before_nodes, wave_before_compile, wave_before_exec = _suite_rows(before)
        wave_after_nodes, wave_after_compile, wave_after_exec = _suite_rows(after)
        wave_features = summarize_nodes(wave_before_nodes, wave_before_compile,
                                        wave_before_exec)
        paired = wave.get("paired_ab")
        if isinstance(paired, dict):
            old_ms = float(paired.get("exec_old_ms", 0) or 0)
            new_ms = float(paired.get("exec_new_ms", 0) or 0)
            if old_ms > 0:
                benefit = (old_ms - new_ms) / old_ms * 100.0
                rows.append({
                    "id": "%s:paired_ab:total_exec" % wid,
                    "wave": wid,
                    "query": "*",
                    "scope": "paired_ab",
                    "target": "total_exec",
                    "action": lever_id,
                    "benefit_pct": benefit,
                    "weight": 2.5,
                    "split": split,
                    "features": wave_features,
                    "source": paired.get("source", wave["feedback"]),
                })
            cop = float(paired.get("compile_old_ms", 0) or 0)
            cnp = float(paired.get("compile_new_ms", 0) or 0)
            if cop > 0:
                benefit = (cop - cnp) / cop * 100.0
                rows.append({
                    "id": "%s:paired_ab:compile" % wid,
                    "wave": wid,
                    "query": "*",
                    "scope": "paired_ab",
                    "target": "compile",
                    "action": lever_id,
                    "benefit_pct": benefit,
                    "weight": 1.5,
                    "split": split,
                    "features": wave_features,
                    "source": paired.get("source", wave["feedback"]),
                })
        if wave_before_exec > 0:
            benefit = (wave_before_exec - wave_after_exec) / wave_before_exec * 100.0
            rows.append({
                "id": "%s:suite:total_exec" % wid,
                "wave": wid,
                "query": "*",
                "scope": "suite",
                "target": "total_exec",
                "action": lever_id,
                "benefit_pct": benefit,
                "weight": 3.0,
                "split": split,
                "features": wave_features,
                "source": wave["feedback"],
            })
        if wave_before_compile > 0:
            benefit = (wave_before_compile - wave_after_compile) / wave_before_compile * 100.0
            rows.append({
                "id": "%s:suite:compile" % wid,
                "wave": wid,
                "query": "*",
                "scope": "suite",
                "target": "compile",
                "action": lever_id,
                "benefit_pct": benefit,
                "weight": 2.0,
                "split": split,
                "features": wave_features,
                "source": wave["feedback"],
            })
        for kind, name in sorted(KIND_NAMES.items()):
            b = sum(int(n.get("elapsed_ns", 0)) for n in wave_before_nodes
                    if int(n.get("kind", -1)) == kind) / 1e6
            a = sum(int(n.get("elapsed_ns", 0)) for n in wave_after_nodes
                    if int(n.get("kind", -1)) == kind) / 1e6
            if b <= 0 or a <= 0:
                continue
            benefit = (b - a) / b * 100.0
            rows.append({
                "id": "%s:suite:%s" % (wid, name),
                "wave": wid,
                "query": "*",
                "scope": "suite",
                "target": name,
                "action": lever_id,
                "benefit_pct": benefit,
                "weight": 2.5,
                "split": split,
                "features": wave_features,
                "source": wave["feedback"],
            })
        for query, bcase in sorted(before_cases.items(), key=lambda item: int(item[0][1:])):
            acase = after_cases.get(query)
            if not acase:
                continue
            features = scenario_features(bcase)
            bexec = case_exec_ms(bcase)
            aexec = case_exec_ms(acase)
            if bexec > 0:
                benefit = (bexec - aexec) / bexec * 100.0
                rows.append({
                    "id": "%s:%s:total_exec" % (wid, query),
                    "wave": wid,
                    "query": query,
                    "scope": "query",
                    "target": "total_exec",
                    "action": lever_id,
                    "benefit_pct": benefit,
                    "weight": 1.0,
                    "split": split,
                    "features": features,
                    "source": wave["feedback"],
                })
            bcomp = case_compile_ms(bcase)
            acomp = case_compile_ms(acase)
            if bcomp > 0:
                benefit = (bcomp - acomp) / bcomp * 100.0
                rows.append({
                    "id": "%s:%s:compile" % (wid, query),
                    "wave": wid,
                    "query": query,
                    "scope": "query",
                    "target": "compile",
                    "action": lever_id,
                    "benefit_pct": benefit,
                    "weight": 0.5,
                    "split": split,
                    "features": features,
                    "source": wave["feedback"],
                })
            for kind, name in sorted(KIND_NAMES.items()):
                bms = kind_ms(bcase, kind)
                ams = kind_ms(acase, kind)
                if bms < 2.0 or ams <= 0:
                    continue
                benefit = (bms - ams) / bms * 100.0
                rows.append({
                    "id": "%s:%s:%s" % (wid, query, name),
                    "wave": wid,
                    "query": query,
                    "scope": "component",
                    "target": name,
                    "action": lever_id,
                    "benefit_pct": benefit,
                    "weight": 0.45,
                    "split": split,
                    "features": features,
                    "source": wave["feedback"],
                })
        rows.extend(extract_native_rows(
            wave, before_cases, native_suite_dir(wave["before_suite"]),
            native_suite_dir(wave["after_suite"])))
    rows.extend(extract_legacy_rows())
    rows.extend(extract_feedback_rows(levers_doc))
    rows.extend(extract_domain_trials(levers_doc))
    real_path = MODEL_DIR / "real_trials.json"
    if real_path.exists():
        real = _load_json(real_path)
        for trial in real.get("trials", []):
            if float(trial.get("benefit_pct", 0.0)) >= 0.0:
                continue
            features = {name: float(trial.get("features", {}).get(name, 0.0))
                        for name in FEATURES}
            source = trial.get("evidence",
                               "docs/models/optimization-advisor/real_trials.json")
            rows.append({
                "id": trial["id"],
                "wave": "real",
                "query": trial["query"],
                "scope": "real_trial",
                "target": "total_exec",
                "action": trial["lever"],
                "benefit_pct": float(trial["benefit_pct"]),
                "weight": float(trial.get("weight", 6.0)),
                "split": "train",
                "features": features,
                "source": source,
            })
            by_kind = {}
            for node in trial.get("nodes", []):
                by_kind.setdefault((node["kind"], node["index"]), node)
            for kind, name in sorted(KIND_NAMES.items()):
                old_ms = sum(float(node.get("old_ms", 0))
                             for (nk, _), node in by_kind.items() if nk == kind)
                new_ms = sum(float(node.get("new_ms", 0))
                             for (nk, _), node in by_kind.items() if nk == kind)
                if old_ms <= 0 or new_ms <= 0:
                    continue
                rows.append({
                    "id": "%s:%s" % (trial["id"], name),
                    "wave": "real",
                    "query": trial["query"],
                    "scope": "real_trial_component",
                    "target": name,
                    "action": trial["lever"],
                    "benefit_pct": (old_ms - new_ms) / old_ms * 100.0,
                    "weight": 3.0,
                    "split": "train",
                    "features": features,
                    "source": source,
                })
    negative = _load_json(MODEL_DIR / "negative_trials.json")
    for trial in negative.get("trials", []):
        suite = _load_json(RECEIPTS / trial["before_suite"] / "profile-suite.json")
        case = suite_cases(suite)[trial["query"]]
        rows.append({
            "id": trial["id"],
            "wave": "negative",
            "query": trial["query"],
            "scope": "negative_trial",
            "target": trial["target"],
            "action": trial["lever"],
            "benefit_pct": float(trial["benefit_pct"]),
            "weight": float(trial.get("weight", 1.0)),
            "split": "train",
            "features": scenario_features(case),
            "source": trial["evidence"],
        })
    return rows


def write_jsonl(path, rows):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    with Path(path).open("w") as handle:
        for row in rows:
            handle.write(json.dumps(row, sort_keys=True) + "\n")


def read_jsonl(path):
    rows = []
    with Path(path).open() as handle:
        for line in handle:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def action_vector(levers, lever_id):
    action = levers[lever_id]["action"]
    return [float(action.get(name, 0.0)) for name in ACTION_DIMS]


def row_action_vector(levers, row):
    if isinstance(row.get("action_vector"), list):
        values = [float(v) for v in row["action_vector"]]
        if len(values) == len(ACTION_DIMS):
            return values
    return action_vector(levers, row["action"])


LEGACY_BASELINE_TOKENS = (
    "vector_base", "staged_generic", "plain_snappy", "baseline", "scalar",
)


def legacy_domain(path, tool, plan, strategy):
    text = " ".join((str(path), str(tool), str(plan), str(strategy))).lower()
    if "pidx" in text:
        return "pidx"
    if "fidx" in text:
        return "fidx"
    if "parquet" in text:
        return "parquet"
    if "join" in text or "sorted_merge" in text or "shared4" in text:
        return "join"
    if "flow" in text or "alloc" in text:
        return "flow"
    return "codegen"


def legacy_action_vector(strategy, candidate, plan, domain):
    """Map a recorded legacy candidate arm to generic capability attributes.

    This is a deterministic translation of historical arm names and explicit
    candidate flags into the same capability vector used by generic levers.
    Baseline arms map to all zeros so benefit is relative to that arm.
    """
    a = {name: 0.0 for name in ACTION_DIMS}

    def lift(name, value):
        a[name] = max(a[name], float(value))

    text = str(strategy or "").lower()
    plan_text = str(plan or "").lower()
    if text in LEGACY_BASELINE_TOKENS or "scalar" in text:
        return [a[name] for name in ACTION_DIMS]
    if domain == "join":
        lift("target_join", 0.5)
    elif domain == "parquet":
        lift("target_io", 0.4)
    elif domain == "flow":
        lift("target_scan", 0.4)
    else:
        lift("target_scan", 0.2)
    if "join" in plan_text:
        lift("target_join", 0.5)
    if "write" in plan_text:
        lift("target_io", 0.8)
        lift("encoding_policy", 0.4)
    if any(token in text for token in ("vec", "simd")):
        lift("simd", 0.9)
        lift("generated_codegen", 0.4)
    if "pack" in text:
        lift("simd", 0.7)
        lift("state_locality", 0.5)
    if "unroll" in text:
        lift("state_locality", 0.4)
    if "branchless" in text or "mask" in text:
        lift("branchless", 0.8)
    if any(token in text for token in ("prefilter", "bitmap", "bloom",
                                       "granule")):
        lift("sparse_bitmap", 0.9)
    if any(token in text for token in ("compact", "defer", "hoist", "carry",
                                       "cache", "reuse", "shared", "staging")):
        lift("state_locality", 0.7)
    if "parallel" in text or int(candidate.get("partitions", 1) or 1) > 1:
        lift("parallelism", 1.0)
    if "prefetch" in text or text.endswith("_pf") or "fread" in text:
        lift("prefetch", 0.8)
    if any(token in text for token in ("direct", "wideskip", "blockpass",
                                       "skip", "match", "semivec", "fused")):
        lift("branchless", 0.5)
        lift("state_locality", 0.5)
    if "pipelined" in text or "fused" in text:
        lift("generated_codegen", 0.4)
        lift("state_locality", 0.6)
    if any(token in text for token in ("adaptive", "mixed", "snappy", "dict",
                                       "encode")):
        lift("encoding_policy", 0.9)
    if "mmap" in text or "fread" in text or "staging" in text:
        lift("target_io", 0.8)
    if "map" in text or "ro" in text:
        lift("prefetch", 0.4)
    if candidate.get("runtime_filter"):
        lift("sparse_bitmap", 0.6)
    if candidate.get("sorted_merge"):
        lift("state_locality", 0.4)
        lift("domain_specialization", 0.5)
    if candidate.get("compact_sums") or candidate.get("compact_counts"):
        lift("state_locality", 0.6)
    if candidate.get("blocked_bloom"):
        lift("sparse_bitmap", 0.7)
    if candidate.get("two_level"):
        lift("state_locality", 0.5)
    if candidate.get("bitmap_filter") or candidate.get("granule_filter"):
        lift("sparse_bitmap", 0.8)
    if candidate.get("hoist_pointers"):
        lift("state_locality", 0.4)
    if candidate.get("block_predicate"):
        lift("branchless", 0.4)
    if "dense" in text or "domain" in text or "closure" in text:
        lift("domain_specialization", 0.7)
    if "project" in text or "prune" in text or "direct" in text:
        lift("projection_pruning", 0.5)
    if "string" in text or "str" in text:
        lift("string_specialized", 0.7)
    if "raw" in text:
        lift("raw_domain", 0.6)
    if "host" in text:
        lift("host_kernel", 0.7)
    if "fidx" in text:
        lift("target_index_query", 0.8)
        lift("index_block_skip", 0.8)
        lift("index_layout", 0.6)
        lift("sparse_bitmap", 0.5)
        lift("state_locality", 0.5)
    if "pidx" in text:
        lift("target_index_build", 0.6)
        lift("target_index_query", 0.8)
        lift("index_block_skip", 0.7)
        lift("index_encoding", 0.8)
        lift("index_layout", 0.5)
    if "posting" in text or "dictionary" in text or "front-coded" in text:
        lift("target_index_build", 0.7)
        lift("target_index_query", 0.6)
        lift("index_encoding", 0.8)
    if "header-only" in text or "block skip" in text or "block-max" in text:
        lift("index_block_skip", 0.9)
    if "generic" in text:
        lift("generated_codegen", 0.3)
    if "defer" in text or "lazy" in text:
        lift("lazy_defer", 0.6)
    if "alloc" in text or "buddy" in text or "slots" in text or "reuse" in text:
        lift("reuse_cache", 0.6)
    if "packed" in text or "format" in text:
        lift("state_locality", 0.4)
    opt = candidate.get("opt_level")
    if isinstance(opt, (int, float)) and 0 <= opt < 3:
        lift("compile_reduction", 0.4)
    return [a[name] for name in ACTION_DIMS]


def legacy_feature_vector(rows, domain):
    features = {name: 0.0 for name in FEATURES}
    features["profile_available"] = 0.0
    features["log_rows_norm"] = math.log10(float(rows or 0) + 1.0) / 7.0
    key = "domain_" + domain
    if key in features:
        features[key] = 1.0
    return features


def extract_legacy_rows():
    """Extract measured candidate-grid arms from every committed receipt."""
    rows = []
    seen = set()
    for path in sorted(RECEIPTS.glob("**/*.json")):
        rel = str(path.relative_to(RECEIPTS))
        if rel.startswith("formal-") or rel.startswith("native-fullchain-"):
            continue
        try:
            doc = _load_json(path)
        except (OSError, ValueError, json.JSONDecodeError):
            continue
        if not isinstance(doc, dict) or not isinstance(doc.get("candidates"), list):
            continue
        candidates = doc["candidates"]
        if not all(isinstance(item, dict) for item in candidates):
            continue
        tool = doc.get("tool", "")
        digest = ""
        identity = doc.get("source_identity")
        if isinstance(identity, dict):
            digest = str(identity.get("repo_digest", ""))
        if not digest:
            digest = str(doc.get("binary_sha256", ""))
        scale = doc.get("scale")
        if scale is None:
            base = path.stem
            if "-sf2" in base or "sf2" in base:
                scale = 2
            elif "-sf1" in base or "sf1" in base:
                scale = 1
        by_plan = {}
        for index, cand in enumerate(candidates):
            plan = str(cand.get("plan", ""))
            median = cand.get("median_ns")
            if not isinstance(median, (int, float)) or median <= 0:
                continue
            if cand.get("eligible") is False or cand.get("exact") is False:
                continue
            by_plan.setdefault(plan, []).append((index, cand))
        for plan, arms in sorted(by_plan.items()):
            if len(arms) < 2:
                continue
            domain = legacy_domain(rel, tool, plan, "")
            scored = []
            for index, cand in arms:
                strategy = str(cand.get("strategy", ""))
                action = legacy_action_vector(strategy, cand, plan, domain)
                scored.append((index, cand, strategy, action))
            baseline = None
            for token in LEGACY_BASELINE_TOKENS:
                for item in scored:
                    if token in item[2].lower():
                        baseline = item
                        break
                if baseline is not None:
                    break
            if baseline is None:
                baseline = min(scored, key=lambda item: (sum(item[3]),
                                                         float(item[1]["median_ns"])))
            base_ns = float(baseline[1]["median_ns"])
            if base_ns <= 0:
                continue
            base_action = baseline[3]
            for index, cand, strategy, action in scored:
                if index == baseline[0] or action == base_action:
                    continue
                median = float(cand["median_ns"])
                benefit = (base_ns - median) / base_ns * 100.0
                if not math.isfinite(benefit):
                    continue
                rows_total = doc.get("rows", doc.get("input_rows", 0))
                if not isinstance(rows_total, (int, float)):
                    rows_total = 0
                key = (digest, tool, plan, strategy, int(rows_total),
                       cand.get("opt_level"), float(median))
                if key in seen:
                    continue
                seen.add(key)
                features = legacy_feature_vector(rows_total, domain)
                rows.append({
                    "id": "legacy:%s:%d:%s" % (path.stem, index, plan),
                    "wave": "legacy",
                    "query": "*",
                    "scope": "legacy_grid",
                    "domain": domain,
                    "target": "total_exec",
                    "action": "legacy_strategy",
                    "action_vector": action,
                    "benefit_pct": benefit,
                    "weight": 0.35,
                    "split": "train",
                    "features": features,
                    "source": "docs/receipts/" + rel,
                })
    return rows


def extract_feedback_rows(levers_doc):
    """Extract measured performance decisions from committed feedback notes.

    The parser reads every historical feedback note (excluding the W21 holdout
    and advisor self-notes), joins wrapped paragraphs, extracts explicit
    millisecond/percent comparisons, and maps each record to a catalog lever
    or a synthetic capability vector. Rows are weak/derived evidence and carry
    low weight; they train the gated historical action prior and feedback CV.
    """
    import re as _re
    levers = levers_doc["levers"]
    wave_doc = _load_json(MODEL_DIR / "waves.json")
    wave_by_note = {}
    for wave in wave_doc.get("waves", []):
        note = Path(wave["feedback"]).name[:4]
        wave_by_note[note] = wave["lever"]
    lever_keywords = [
        ("join_probe_prefilter", r"probe-key|build-side (join )?prefilter|join build prefilter|prefiltered build"),
        ("join_predicate_pushdown", r"join predicate pushdown|cross-side or|cross-side predicate|necessary-condition predicate|pushdown across inner join|predicate pushdown across"),
        ("flow_buddy_scan_buffer", r"flow buddy|scan buffer life|single scan buffer|scan pool"),
        ("join_sorted_merge_bridge", r"sorted[- ]merge|skip[- ]block|skip[- ]run"),
        ("flow_vector_plan_bridge", r"flow vector|flow lane|flow kernel|columnar aggregate|flow strategy|flow_{0,1}(agent|q1|q6|q14)"),
        ("parquet_columnar_source_bridge", r"parquet"),
        ("value_memoization_cache", r"value memoiz|memoization cache|dec2/date value cache"),
        ("host_group_expression", r"flat host group expression|host group expression|group expression evaluation"),
        ("mmap_prefault", r"mmap prefault|prefault|thp advice"),
        ("packed_field_dispatch", r"packed type\+target|packed field dispatch|packed_field"),
        ("probe_heavy_direct_join", r"probe-heavy direct|direct join copy"),
        ("host_conj_vector_narrow_str", r"host conjunction|vectorized host conj|narrow string|short literal|same-column or"),
        ("string_branchless_cache", r"branchless string|padded raw|cached expression|string short-circuit|generated string"),
        ("branchless_host_filters", r"branchless host|host filter compaction|branchless compaction|filter compaction"),
        ("hot_raw_semi_probe", r"hot raw|semi/anti host probe|semi probe|unrolled raw"),
        ("join_word_bitmap", r"word-bitmap|word bitmap|sparse host join|join prefilter"),
        ("cache_kernel", r"cachekernel|cache kernel|probe-aware join bucket|interleaved direct group"),
        ("raw_dispatch_mem2reg", r"raw dispatch|mem2reg|ordered raw field"),
        ("raw_table_decode", r"raw table|dec2 mask|field type"),
        ("raw_simd_parse", r"raw simd|digit/date parsing|single-pass dec2"),
        ("host_vector_compare", r"host vector compare|sse2 mask loop|int32 comparison filter"),
        ("host_range_filter", r"host range filter|same-column numeric range|range filter"),
        ("host_join_probe", r"host join probe|sampled host|sparse fixed-width"),
        ("compact_lazy_offsets", r"compact lazy|lazy offset"),
        ("host_group_single_key", r"single-key group|host single-key|host single key"),
        ("raw_short_digit_swar", r"short-digit|short digit|swar"),
        ("host_project_string_filters", r"host project|string filters rank|project and string"),
        ("host_scalar_filters_rank", r"host scalar filter|scalar filter|top-n"),
        ("host_group_join_build", r"host group and join build|host group|join build swap"),
        ("fanout_liveness_like", r"fanout|liveness-like|like-domain"),
        ("tiled_operator_fusion", r"tiled operator fusion|operator fusion"),
        ("scan_filter_fusion", r"scan/filter fusion|scan filter fusion"),
        ("lazy_payload_decode", r"lazy payload|payload materialization"),
        ("raw_predicate_pushdown", r"raw-domain predicate|raw predicate pushdown|predicate pushdown"),
        ("bounded_topk_heap", r"bounded top-k|bounded topk|top-n heap|topn heap"),
    ]
    action_tokens = [
        (r"vec4|masked_simd|\bvec\b|vector", "vector"),
        (r"prefilter", "prefilter"),
        (r"prefetch", "prefetch"),
        (r"skip[- ]block|skip[- ]run|match[- ]run|skip mask|match mask", "skip match"),
        (r"branchless", "branchless"),
        (r"sorted[- ]merge", "sorted_merge"),
        (r"blockpass|block pass", "blockpass"),
        (r"parallel\d*|partitions?", "parallel4"),
        (r"defer|compact|hoist|carry|packed", "compact defer"),
        (r"fused|pipelined", "fused"),
        (r"direct", "direct"),
        (r"hash", "hash"),
        (r"staging", "staging"),
        (r"snappy|codec|encode|writer", "adaptive encode"),
        (r"hugepage|huge page|mmap|fread", "fread"),
        (r"runtime filter|bloom|bitmap|prefilter", "prefilter bitmap"),
    ]
    bad = _re.compile(
        r"(margin|pass rate|pass-rate|passing|selectivity|coverage|unique|"
        r"target_gain|percentage|ratio|relMAD|MAD|share|fraction|budget|"
        r"capacity|threshold|bytes|groups?\s*=|rows?[:=]|/row|per row|passes|"
        r"keeps\s+~?\d|kept\s+~?\d|retains\s+~?\d|survives|samples|instructions|cycles|"
        r"footprint|peak|differs|magnitude|noise|apart|within|dropped from|"
        r"rejects\s+\d+|receipts refreshed|quiet-verified|DuckDB time|"
        r"execute range|compile total)", _re.I)
    neg = _re.compile(r"(slower|regress|worse|penalt|loss|rejected|reject|退化|变慢)", _re.I)
    pos = _re.compile(
        r"(faster|speedup|gain|won|winner|\bwin\b|ahead|improve|提升|收益|"
        r"reduc\w*\s+time|cut\w*\s+time|drop\w*\s+time)", _re.I)
    perf = _re.compile(
        r"(faster|slower|regress|speedup|gain|won|winner|\bwin\b|ahead|"
        r"improve|worse|rejected|reject|penalt|loss)", _re.I)
    holdout_feedback = {Path(w["feedback"]).name[:4]
                        for w in wave_doc.get("waves", [])
                        if w.get("split") == "holdout"}

    def choose_action(text, note):
        low = text.lower()
        for lever_id, pattern in lever_keywords:
            if _re.search(pattern, low):
                return lever_id, None, 1.0
        tokens = []
        for pattern, token in action_tokens:
            if _re.search(pattern, low):
                tokens.append(token)
        if tokens:
            domain = legacy_domain(text, "", "", " ".join(tokens))
            vector = legacy_action_vector(" ".join(tokens), {}, "", domain)
            if sum(vector) >= 0.15:
                return "feedback_" + note, vector, 0.6
        if note in wave_by_note:
            return wave_by_note[note], None, 0.4
        return None, None, 0.0

    def nearest_sign(context, start, end):
        before = context[max(0, start - 55):start]
        after = context[end:end + 55]
        if neg.search(before) or neg.search(after):
            return -1
        if pos.search(before) or pos.search(after):
            return 1
        return 0

    rows = []
    feedback_dir = ROOT / "feedback"
    for path in sorted(feedback_dir.glob("0*.md")):
        note = path.name[:4]
        if not note.isdigit() or (182 <= int(note) < 189) or note in holdout_feedback:
            continue
        raw = path.read_text()
        parts = raw.split("---", 2)
        body = parts[2] if len(parts) >= 3 else raw
        title_match = _re.search(r'^title:\s*"([^"]+)"', raw, _re.M)
        area_match = _re.search(r"^area:\s*\[(.*?)\]", raw, _re.M)
        title = title_match.group(1) if title_match else ""
        area = area_match.group(1) if area_match else ""
        blocks = []
        current = []
        for rawline in body.splitlines():
            line = rawline.strip()
            if not line:
                if current:
                    blocks.append(" ".join(current))
                    current = []
                continue
            if line.startswith("|") or line.startswith("```") or line.startswith("#"):
                if current:
                    blocks.append(" ".join(current))
                    current = []
                blocks.append(line)
            else:
                current.append(line)
        if current:
            blocks.append(" ".join(current))
        for block in blocks:
            line = block.strip()
            if (not line or line.startswith("|--") or line.startswith("|---")
                    or line.startswith("```") or line.startswith("#")):
                continue
            evidence = []
            two_ms = _re.search(
                r"(\d+(?:\.\d+)?)\s*ms[^|]*?(?:\|\s*|\s+)(\d+(?:\.\d+)?)\s*ms",
                line)
            if two_ms and perf.search(line) and not bad.search(line):
                a = float(two_ms.group(1))
                b = float(two_ms.group(2))
                benefit = (a - b) / a * 100.0
                if neg.search(line) and b > a and abs(benefit) <= 200:
                    evidence.append((benefit, 0.5, line))
                elif pos.search(line) and b < a and abs(benefit) <= 200:
                    evidence.append((benefit, 0.5, line))
            if not evidence:
                for arrow in _re.finditer(
                        r"(\d+(?:\.\d+)?)\s*(ms|ns|s)?\s*(?:->|→)\s*"
                        r"(\d+(?:\.\d+)?)\s*(ms|ns|s)", line):
                    a = float(arrow.group(1))
                    b = float(arrow.group(3))
                    unit = arrow.group(2) or arrow.group(4)
                    if unit == "s":
                        a *= 1000.0
                        b *= 1000.0
                    if a <= 0 or b <= 0:
                        continue
                    benefit = (a - b) / a * 100.0
                    snippet = line[max(0, arrow.start() - 65):arrow.end() + 40]
                    if abs(benefit) <= 200 and not bad.search(snippet):
                        evidence.append((benefit, 0.5, snippet))
            if not evidence and perf.search(line):
                for pct in _re.finditer(r"([+-]?\d+(?:\.\d+)?)\s*%", line):
                    sign = nearest_sign(line, pct.start(), pct.end())
                    if not sign:
                        continue
                    value = abs(float(pct.group(1)))
                    snippet = line[max(0, pct.start() - 70):pct.end() + 70]
                    if value <= 60 and not bad.search(snippet):
                        evidence.append((sign * value, 0.25, snippet))
            for benefit, weight, snippet in evidence:
                lever_id, vector, confidence = choose_action(snippet, note)
                if not lever_id:
                    continue
                if vector is None:
                    vector = action_vector(levers, lever_id)
                if sum(vector) < 0.1:
                    continue
                low = (title + " " + area + " " + snippet).lower()
                domain = legacy_domain(
                    low, "", "", "")
                features = legacy_feature_vector(
                    snapshot_rows(low), domain)
                rows.append({
                    "id": "fb:%s:%d" % (note, len(rows)),
                    "wave": "feedback",
                    "feedback_id": note,
                    "query": "*",
                    "scope": "feedback_note",
                    "target": "total_exec",
                    "action": lever_id,
                    "action_vector": vector,
                    "benefit_pct": benefit,
                    "weight": weight * confidence,
                    "split": "train",
                    "features": features,
                    "source": "feedback/" + path.name,
                })
    # Keep at most four strongest records per feedback note and lever.
    grouped = {}
    for row in rows:
        grouped.setdefault((row["feedback_id"], row["action"]), []).append(row)
    capped = []
    for items in grouped.values():
        seen = set()
        kept = 0
        for row in sorted(items, key=lambda r: -abs(r["benefit_pct"])):
            key = round(row["benefit_pct"], 1)
            if key in seen:
                continue
            seen.add(key)
            capped.append(row)
            kept += 1
            if kept >= 4:
                break
    return capped


def snapshot_rows(text):
    match = re.search(r"(\d[\d,]*)\s*(?:rows|documents|docs|postings)\b", text)
    if not match:
        return 0
    try:
        return int(match.group(1).replace(",", ""))
    except ValueError:
        return 0


def extract_domain_trials(levers_doc):
    path = MODEL_DIR / "domain_trials.json"
    if not path.exists():
        return []
    levers = levers_doc["levers"]
    rows = []
    doc = _load_json(path)
    for trial in doc.get("trials", []):
        lever_id = trial["lever"]
        if lever_id not in levers:
            raise ValueError("unknown domain trial lever " + lever_id)
        features = {name: 0.0 for name in FEATURES}
        for key, value in trial.get("features", {}).items():
            if key in features:
                features[key] = float(value)
        rows.append({
            "id": trial["id"],
            "wave": "domain",
            "query": "*",
            "scope": "domain_trial",
            "domain": trial.get("domain", ""),
            "target": "total_exec",
            "action": lever_id,
            "action_vector": action_vector(levers, lever_id),
            "benefit_pct": float(trial["benefit_pct"]),
            "weight": float(trial.get("weight", 0.5)),
            "split": "train",
            "features": features,
            "source": trial.get("source", "docs/models/optimization-advisor/domain_trials.json"),
        })
    return rows


def native_suite_dir(suite_name):
    if suite_name.startswith("fullchain-opt-"):
        return "native-fullchain-" + suite_name[len("fullchain-opt-"):]
    return None


def extract_native_rows(wave, before_cases, before_native, after_native):
    rows = []
    if not before_native or not after_native:
        return rows
    old_dir = RECEIPTS / before_native
    new_dir = RECEIPTS / after_native
    if not old_dir.is_dir() or not new_dir.is_dir():
        return rows
    wid = wave["id"]
    lever_id = wave["lever"]
    split = wave["split"]
    for raw_path in sorted(old_dir.glob("compare-rel-q*-sf*.json")):
        name = raw_path.name
        query = name.split("-")[2]
        scale = name.split("-")[3].split(".")[0]
        after_path = new_dir / name
        if not after_path.exists():
            continue
        try:
            old = _load_json(raw_path)
            new = _load_json(after_path)
        except (OSError, ValueError, json.JSONDecodeError):
            continue
        old_ratio = old.get("aigen_over_duckdb")
        new_ratio = new.get("aigen_over_duckdb")
        if not old_ratio or not new_ratio or old_ratio <= 0:
            continue
        case = before_cases.get(query)
        if not case:
            continue
        benefit = (float(old_ratio) - float(new_ratio)) / float(old_ratio) * 100.0
        rows.append({
            "id": "%s:%s:%s:native_ratio" % (wid, query, scale),
            "wave": wid,
            "query": query,
            "scale": scale,
            "scope": "native_receipt",
            "target": "total_exec",
            "action": lever_id,
            "benefit_pct": benefit,
            "weight": 0.5,
            "split": split,
            "features": scenario_features(case),
            "source": "docs/receipts/%s -> %s" % (before_native, after_native),
        })
    return rows


def design_row(features, stats, action):
    x = []
    for name in FEATURES:
        mean, std = stats[name]
        x.append((float(features.get(name, 0.0)) - mean) / std)
    interaction = []
    for xv in x:
        for av in action:
            interaction.append(xv * av)
    return [1.0] + x + list(action) + interaction


def design_prior(features, action):
    x = [float(features.get(name, 0.0)) for name in PRIOR_FEATURES]
    return [1.0] + x + list(action)


def fit_action_prior(rows, lam=PRIOR_LAMBDA, clip=PRIOR_CLIP):
    import numpy as np
    prior_rows = [row for row in rows
                  if row["scope"] in ("legacy_grid", "feedback_note", "domain_trial")
                  and row["split"] == "train"]
    if not prior_rows:
        return None
    Z = [design_prior(row["features"], row["action_vector"])
         for row in prior_rows]
    y = [max(-clip, min(clip, float(row["benefit_pct"])))
         for row in prior_rows]
    weights = [float(row.get("weight", 1.0)) for row in prior_rows]
    zmat = np.asarray(Z, dtype=float)
    yvec = np.asarray(y, dtype=float)
    wvec = np.asarray(weights, dtype=float)
    weighted = zmat * wvec[:, None]
    gram = zmat.T @ weighted
    reg = np.eye(gram.shape[0]) * lam
    reg[0, 0] = 0.0
    theta = np.linalg.solve(gram + reg, weighted.T @ yvec)
    pred = zmat @ theta
    rmse = math.sqrt(float(np.average((pred - yvec) ** 2, weights=wvec)))
    return {
        "features": PRIOR_FEATURES,
        "weights": [float(v) for v in theta],
        "lambda": float(lam),
        "rows": len(prior_rows),
        "train_rmse": rmse,
    }


def predict_prior(prior, features, action):
    if not prior:
        return 0.0
    x = design_prior(features, action)
    return sum(float(w) * v for w, v in zip(prior["weights"], x))


def fit_model(rows, levers_doc, excluded_waves, lam, clip=TRAIN_CLIP,
              prior_weight=None):
    import numpy as np
    if prior_weight is None:
        prior_weight = PRIOR_WEIGHT
    levers = levers_doc["levers"]
    train_rows = [row for row in rows
                  if row["split"] == "train" and row["wave"] not in excluded_waves]
    profile_rows = [row for row in train_rows
                    if row["scope"] not in ("legacy_grid", "feedback_note",
                                            "domain_trial")]
    feature_stats = {}
    profile_feature_rows = [row for row in profile_rows
                            if float(row["features"].get("profile_available", 1.0)) >= 0.5]
    stat_rows = profile_feature_rows if len(profile_feature_rows) >= 16 else profile_rows
    for name in FEATURES:
        values = [float(row["features"].get(name, 0.0)) for row in stat_rows]
        mean = sum(values) / len(values) if values else 0.0
        var = sum((v - mean) ** 2 for v in values) / len(values) if values else 0.0
        feature_stats[name] = (mean, math.sqrt(var) if var > 1e-12 else 1.0)
    heads = {}
    for head in HEADS:
        selected = [row for row in profile_rows if row["target"] == head]
        if not selected:
            continue
        Z = []
        y = []
        weights = []
        for row in selected:
            action = row_action_vector(levers, row)
            Z.append(design_row(row["features"], feature_stats, action))
            y.append(max(-clip, min(clip, float(row["benefit_pct"]))))
            weights.append(TARGET_WEIGHTS[head] * float(row.get("weight", 1.0)))
        zmat = np.asarray(Z, dtype=float)
        yvec = np.asarray(y, dtype=float)
        wvec = np.asarray(weights, dtype=float)
        weighted = zmat * wvec[:, None]
        gram = zmat.T @ weighted
        reg = np.eye(gram.shape[0]) * lam
        reg[0, 0] = 0.0
        rhs = weighted.T @ yvec
        theta = np.linalg.solve(gram + reg, rhs)
        pred = zmat @ theta
        rmse = math.sqrt(float(np.average((pred - yvec) ** 2, weights=wvec)))
        bias = float(theta[0])
        offset = 1
        nfeat = len(FEATURES)
        naction = len(ACTION_DIMS)
        w_x = [float(v) for v in theta[offset:offset + nfeat]]
        offset += nfeat
        w_a = [float(v) for v in theta[offset:offset + naction]]
        offset += naction
        inter = theta[offset:].reshape(nfeat, naction)
        heads[head] = {
            "bias": bias,
            "w_x": w_x,
            "w_a": w_a,
            "b": [[float(v) for v in row] for row in inter],
            "lambda": float(lam),
            "train_rmse": rmse,
            "rows": len(selected),
        }
    prior = fit_action_prior(train_rows)
    return {
        "schema_version": 1,
        "name": "aigen-optimization-advisor",
        "model_type": "bilinear_ridge_plus_history_prior",
        "features": FEATURES,
        "actions": ACTION_DIMS,
        "feature_stats": {name: {"mean": stats[0], "std": stats[1]}
                          for name, stats in feature_stats.items()},
        "heads": heads,
        "action_prior": prior,
        "prior_weight": float(prior_weight),
        "excluded_waves": sorted(excluded_waves),
        "lambda": float(lam),
        "train_clip_pct": float(clip),
        "training_waves": sorted({row["wave"] for row in profile_rows
                                  if row["wave"] not in ("negative", "legacy", "real")}),
        "source": "docs/receipts/fullchain-opt-*/profile-suite.json + native-fullchain-*/compare-rel-*.json + legacy candidate grids",
        "row_scopes": sorted({row["scope"] for row in train_rows}),
    }

def predict_head(model, head, features, action):
    if head not in model["heads"]:
        return 0.0
    params = model["heads"][head]
    stats = model["feature_stats"]
    x = []
    for name in model["features"]:
        st = stats[name]
        x.append((float(features.get(name, 0.0)) - st["mean"]) / st["std"])
    total = params["bias"]
    total += sum(w * v for w, v in zip(params["w_x"], x))
    total += sum(w * v for w, v in zip(params["w_a"], action))
    for i, xv in enumerate(x):
        row = params["b"][i]
        total += xv * sum(b * a for b, a in zip(row, action))
    return total


def objective_scores(levers_doc, lever_id, action):
    proxy = levers_doc.get("objective_proxy", {})
    result = {}
    for objective, weights in proxy.items():
        value = 0.0
        for index, name in enumerate(ACTION_DIMS):
            value += float(weights.get(name, 0.0)) * action[index]
        result[objective] = max(0.0, min(1.0, value))
    return result


def recommend(model, levers_doc, features, top_k=5, rank_by="balanced",
              exclude=None):
    exercises = []
    levers = levers_doc["levers"]
    exclude = set(exclude or [])
    domain_filter = None
    if float(features.get("domain_fidx", 0.0)) >= 0.5:
        domain_filter = "fidx"
    elif float(features.get("domain_pidx", 0.0)) >= 0.5:
        domain_filter = "pidx"
    for lever_id, lever in levers.items():
        if lever_id in exclude or not lever.get("recommend", True):
            continue
        if domain_filter and lever.get("family") != domain_filter:
            continue
        action = action_vector(levers, lever_id)
        total = predict_head(model, "total_exec", features, action)
        prior_gate = max(0.0, 1.0 - float(
            features.get("profile_available", 1.0)))
        total += (model.get("prior_weight", 0.0) * prior_gate
                  * predict_prior(model.get("action_prior"), features, action))
        comps = {name: predict_head(model, name, features, action)
                 for name in ("scan", "filter", "join", "group")}
        obj = objective_scores(levers_doc, lever_id, action)
        objective_mean = sum(obj.values()) / max(len(obj), 1)
        rmse = model["heads"].get("total_exec", {}).get("train_rmse", 1.0)
        confidence = 1.0 / (1.0 + rmse / max(total, 0.5))
        latency_rank = total
        if rank_by == "pipeline":
            rank_score = obj.get("cpu_pipeline", 0.0)
        elif rank_by == "cache":
            rank_score = obj.get("cache_utilization", 0.0)
        elif rank_by == "mem":
            rank_score = obj.get("mem_power", 0.0)
        elif rank_by == "latency":
            rank_score = total
        else:
            rank_score = total + 0.3 * (objective_mean - 0.5)
        exercises.append({
            "lever": lever_id,
            "title": lever["title"],
            "family": lever.get("family", ""),
            "predicted_gain_pct": round(total, 3),
            "predicted_components_pct": {k: round(v, 3) for k, v in comps.items()},
            "objective_scores": {k: round(v, 3) for k, v in obj.items()},
            "confidence": round(confidence, 3),
            "latency_rank_score": latency_rank,
            "rank_score": rank_score,
            "evidence": lever.get("evidence", []),
        })
    exercises.sort(key=lambda item: (-item["rank_score"], -item["predicted_gain_pct"],
                                     item["lever"]))
    for rank, item in enumerate(exercises, 1):
        item["rank"] = rank
        if rank <= top_k:
            item["latency_rank_score"] = round(item["latency_rank_score"], 3)
            item["rank_score"] = round(item["rank_score"], 3)
    return exercises


def wave_actuals(before_suite, after_suite):
    before = _load_json(RECEIPTS / before_suite / "profile-suite.json")
    after = _load_json(RECEIPTS / after_suite / "profile-suite.json")
    bnodes, bcomp, bexec = _suite_rows(before)
    anodes, acomp, aexec = _suite_rows(after)
    feature = summarize_nodes(bnodes, bcomp, bexec)
    total = ((bexec - aexec) / bexec * 100.0) if bexec else 0.0
    comp_benefit = {}
    for kind, name in KIND_NAMES.items():
        b = sum(int(n.get("elapsed_ns", 0)) for n in bnodes
                if int(n.get("kind", -1)) == kind) / 1e6
        a = sum(int(n.get("elapsed_ns", 0)) for n in anodes
                if int(n.get("kind", -1)) == kind) / 1e6
        comp_benefit[name] = ((b - a) / b * 100.0) if b else 0.0
    return feature, total, comp_benefit


def evaluate_groups(rows, levers_doc, excluded_waves, lam):
    """Leave-one-wave-out CV over training waves."""
    levers = levers_doc["levers"]
    train_rows = [row for row in rows
                  if row["split"] == "train" and row["wave"] not in excluded_waves]
    wave_specs = _load_json(MODEL_DIR / "waves.json")["waves"]
    wave_map = {w["id"]: w for w in wave_specs}
    wave_order = [w["id"] for w in wave_specs]
    lever_by_wave = {w["id"]: w["lever"] for w in wave_specs}
    waves = [wid for wid in wave_order if wid in {row["wave"] for row in train_rows}]
    top1 = top3 = total_waves = 0
    preds = []
    truths = []
    comp_preds = []
    comp_truths = []
    details = []
    for held in waves:
        model = fit_model(rows, levers_doc, excluded_waves | {held}, lam)
        spec = wave_map[held]
        feature, actual, actual_comp = wave_actuals(spec["before_suite"],
                                                    spec["after_suite"])
        prior = {lever_by_wave[w] for w in wave_order
                 if wave_order.index(w) < wave_order.index(held)}
        historical_future = {lid for lid, lev in levers.items()
                             if lev.get("historical") is False}
        recs = recommend(model, levers_doc, feature, top_k=5,
                         rank_by="balanced", exclude=prior | historical_future)
        latency = sorted(recs, key=lambda item: -item["predicted_gain_pct"])
        latency_rank = next((i + 1 for i, item in enumerate(latency)
                             if item["lever"] == spec["lever"]), 999)
        balanced_rank = next((i + 1 for i, item in enumerate(recs)
                              if item["lever"] == spec["lever"]), 999)
        best_pred = latency[0]["predicted_gain_pct"]
        pred_item = next(item for item in recs if item["lever"] == spec["lever"])
        pred_actual_lever = pred_item["predicted_gain_pct"]
        preds.append(pred_actual_lever)
        truths.append(actual)
        for comp_name in ("scan", "filter", "join", "group"):
            comp_preds.append(pred_item["predicted_components_pct"][comp_name])
            comp_truths.append(actual_comp.get(comp_name, 0.0))
        total_waves += 1
        top1 += 1 if latency_rank == 1 else 0
        top3 += 1 if latency_rank <= 3 else 0
        details.append({
            "wave": held,
            "actual_lever": spec["lever"],
            "actual_benefit_pct": round(actual, 3),
            "predicted_actual_lever_gain_pct": round(pred_actual_lever, 3),
            "predicted_top1": latency[0]["lever"],
            "latency_rank": latency_rank,
            "balanced_rank": balanced_rank,
            "top3_levers": [item["lever"] for item in latency[:3]],
            "actual_components_pct": {k: round(v, 3) for k, v in actual_comp.items()},
            "predicted_components_pct": pred_item["predicted_components_pct"],
        })
    if total_waves:
        mae = sum(abs(p - t) for p, t in zip(preds, truths)) / total_waves
        mean_t = sum(truths) / total_waves
        ss_tot = sum((t - mean_t) ** 2 for t in truths)
        ss_res = sum((p - t) ** 2 for p, t in zip(preds, truths))
        r2 = 1.0 - ss_res / ss_tot if ss_tot > 1e-9 else 0.0
        mean_p = sum(preds) / total_waves
        cov = sum((p - mean_p) * (t - mean_t) for p, t in zip(preds, truths))
        var_p = sum((p - mean_p) ** 2 for p in preds)
        corr = cov / math.sqrt(var_p * ss_tot) if var_p > 1e-9 and ss_tot > 1e-9 else 0.0
    else:
        mae = r2 = corr = 0.0
    if comp_preds:
        comp_mae = sum(abs(p - t) for p, t in zip(comp_preds, comp_truths)) / len(comp_preds)
        mean_ct = sum(comp_truths) / len(comp_truths)
        ss_ct = sum((t - mean_ct) ** 2 for t in comp_truths)
        ss_cr = sum((p - t) ** 2 for p, t in zip(comp_preds, comp_truths))
        comp_r2 = 1.0 - ss_cr / ss_ct if ss_ct > 1e-9 else 0.0
    else:
        comp_mae = comp_r2 = 0.0
    return {
        "lambda": lam,
        "waves": total_waves,
        "top1": top1,
        "top3": top3,
        "top1_rate": top1 / total_waves if total_waves else 0.0,
        "top3_rate": top3 / total_waves if total_waves else 0.0,
        "wave_benefit_mae_pp": mae,
        "wave_benefit_r2": r2,
        "wave_benefit_corr": corr,
        "component_benefit_mae_pp": comp_mae,
        "component_benefit_r2": comp_r2,
        "details": details,
    }


def evaluate_feedback(rows, levers_doc):
    """Leave-one-note-out sign/MAE evaluation of feedback action prior."""
    feedback = [row for row in rows if row["scope"] == "feedback_note"]
    notes = sorted({row.get("feedback_id", "") for row in feedback})
    preds = []
    truths = []
    for held in notes:
        train = [row for row in rows
                 if not (row["scope"] == "feedback_note"
                         and row.get("feedback_id", "") == held)]
        prior = fit_action_prior(train)
        for row in feedback:
            if row.get("feedback_id", "") != held:
                continue
            pred = predict_prior(prior, row["features"], row["action_vector"])
            truth = max(-PRIOR_CLIP, min(PRIOR_CLIP, float(row["benefit_pct"])))
            preds.append(pred)
            truths.append(truth)
    if preds:
        hits = sum(1 for p, t in zip(preds, truths) if (p >= 0) == (t >= 0))
        sign = hits / len(preds)
        mae = sum(abs(p - t) for p, t in zip(preds, truths)) / len(preds)
        mean_t = sum(truths) / len(truths)
        ss = sum((t - mean_t) ** 2 for t in truths)
        r2 = (1.0 - sum((p - t) ** 2 for p, t in zip(preds, truths)) / ss
              if ss > 1e-9 else 0.0)
    else:
        sign = mae = r2 = 0.0
    return {
        "rows": len(feedback),
        "notes": len(notes),
        "sign_accuracy": sign,
        "mae_pp": mae,
        "r2": r2,
        "evaluation": "leave_one_note_out",
        "target_clip_pp": PRIOR_CLIP,
    }


def evaluate_legacy(rows, levers_doc, lam):
    """Leave-one-domain-out evaluation of the historical action prior."""
    legacy = [row for row in rows if row["scope"] == "legacy_grid"]
    domains = sorted({row.get("domain", "codegen") for row in legacy})
    details = []
    all_preds = []
    all_truths = []
    for held in domains:
        train = [row for row in rows
                 if not (row["scope"] == "legacy_grid"
                         and row.get("domain", "codegen") == held)]
        prior = fit_action_prior(train)
        for row in legacy:
            if row.get("domain", "codegen") != held:
                continue
            pred = predict_prior(prior, row["features"], row["action_vector"])
            truth = max(-PRIOR_CLIP, min(PRIOR_CLIP, float(row["benefit_pct"])))
            all_preds.append(pred)
            all_truths.append(truth)
    if all_preds:
        sign_hits = sum(1 for p, t in zip(all_preds, all_truths)
                        if (p >= 0.0) == (t >= 0.0))
        sign_acc = sign_hits / len(all_preds)
        mae = sum(abs(p - t) for p, t in zip(all_preds, all_truths)) / len(all_preds)
        mean_t = sum(all_truths) / len(all_truths)
        ss_tot = sum((t - mean_t) ** 2 for t in all_truths)
        ss_res = sum((p - t) ** 2 for p, t in zip(all_preds, all_truths))
        r2 = 1.0 - ss_res / ss_tot if ss_tot > 1e-9 else 0.0
    else:
        sign_acc = mae = r2 = 0.0
    for domain in domains:
        subset = [row for row in legacy if row.get("domain", "codegen") == domain]
        details.append({"domain": domain, "rows": len(subset)})
    return {
        "domains": domains,
        "rows": len(legacy),
        "sign_accuracy": sign_acc,
        "mae_pp": mae,
        "r2": r2,
        "details": details,
        "evaluation": "leave_one_domain_out",
        "target_clip_pp": PRIOR_CLIP,
    }

def cmd_dataset(args):
    rows = build_dataset()
    write_jsonl(args.out, rows)
    print(json.dumps({"rows": len(rows), "out": str(args.out)}, indent=2))
    return 0


def cmd_train(args):
    import numpy as np  # noqa: F401
    rows = read_jsonl(args.dataset) if args.dataset else build_dataset()
    write_jsonl(MODEL_DIR / "dataset.jsonl", rows)
    specs = _load_json(MODEL_DIR / "waves.json")
    excluded = set(args.exclude_wave or [])
    lam = args.lambda_value
    if args.select_lambda:
        grid = [1.0, 5.0, 20.0, 50.0, 100.0, 200.0]
        if args.select_lambda == "auto":
            chosen = []
            for lam_value in grid:
                cv = evaluate_groups(rows, _load_json(MODEL_DIR / "levers.json"),
                                     excluded, lam_value)
                chosen.append((cv["top1_rate"], -cv["wave_benefit_mae_pp"], -lam_value, cv))
            best = max(chosen, key=lambda item: item[:3])
            lam = best[3]["lambda"]
        else:
            lam = float(args.select_lambda)
    model = fit_model(rows, _load_json(MODEL_DIR / "levers.json"),
                      excluded, lam)
    model["training_waves"] = [w for w in specs["training_waves"] if w not in excluded]
    model_path = Path(args.model)
    model_path.parent.mkdir(parents=True, exist_ok=True)
    model_path.write_text(json.dumps(model, indent=2) + "\n")
    cv = evaluate_groups(rows, _load_json(MODEL_DIR / "levers.json"),
                         excluded, lam)
    metrics = {
        "schema_version": 1,
        "model": model_path.name,
        "training_waves": model["training_waves"],
        "excluded_waves": sorted(excluded),
        "lambda": lam,
        "rows": len(rows),
        "heads": {head: {"rows": params["rows"], "train_rmse_pp": params["train_rmse"]}
                  for head, params in model["heads"].items()},
        "row_scopes": sorted({row["scope"] for row in rows}),
        "scope_counts": {scope: sum(1 for row in rows if row["scope"] == scope)
                         for scope in sorted({row["scope"] for row in rows})},
        "legacy_cv": evaluate_legacy(rows, _load_json(MODEL_DIR / "levers.json"), lam),
        "feedback_cv": evaluate_feedback(rows, _load_json(MODEL_DIR / "levers.json")),
        "real_trial_eval": [
            {
                "id": row["id"],
                "lever": row["action"],
                "query": row["query"],
                "predicted_gain_pct": round(predict_head(
                    model, "total_exec", row["features"],
                    row_action_vector(_load_json(MODEL_DIR / "levers.json")["levers"], row)), 3),
                "actual_gain_pct": round(float(row["benefit_pct"]), 3),
                "error_pp": round(predict_head(
                    model, "total_exec", row["features"],
                    row_action_vector(_load_json(MODEL_DIR / "levers.json")["levers"], row))
                    - float(row["benefit_pct"]), 3),
            }
            for row in rows if row["scope"] == "real_trial"
        ],
        "lowo_cv": cv,
    }
    Path(args.metrics).write_text(json.dumps(metrics, indent=2) + "\n")
    print(json.dumps({"model": str(model_path), "metrics": str(args.metrics),
                      "lambda": lam, "rows": len(rows),
                      "lowo_top1": cv["top1_rate"], "lowo_top3": cv["top3_rate"],
                      "lowo_mae_pp": cv["wave_benefit_mae_pp"],
                      "legacy_sign": metrics["legacy_cv"]["sign_accuracy"],
                      "legacy_mae_pp": metrics["legacy_cv"]["mae_pp"],
                      "feedback_rows": metrics["feedback_cv"]["rows"],
                      "feedback_notes": metrics["feedback_cv"]["notes"],
                      "feedback_sign": metrics["feedback_cv"]["sign_accuracy"]}, indent=2))
    return 0


def cmd_predict(args):
    model = _load_json(args.model)
    levers_doc = _load_json(MODEL_DIR / "levers.json")
    if args.features:
        scenario = {"features": json.loads(args.features)}
    else:
        scenario = _load_json(args.scenario)
    features = scenario_features(scenario)
    exclude = set(args.exclude_lever or [])
    if isinstance(scenario, dict):
        exclude |= set(scenario.get("implemented_levers", []))
    recs = recommend(model, levers_doc, features, top_k=args.top,
                     rank_by=args.rank_by, exclude=exclude)
    output = {
        "scenario_features": {k: round(v, 4) for k, v in features.items()},
        "model": model.get("name"),
        "model_training_waves": model.get("training_waves"),
        "rank_by": args.rank_by,
        "top": recs[0] if recs else None,
        "recommendations": recs,
        "recommendations_top_k": [item for item in recs if item["rank"] <= args.top],
    }
    text = json.dumps(output, indent=2)
    if args.out:
        Path(args.out).write_text(text + "\n")
    print(text)
    return 0


def cmd_regress(args):
    model = _load_json(args.model)
    levers_doc = _load_json(MODEL_DIR / "levers.json")
    specs = _load_json(MODEL_DIR / "waves.json")
    target_wave = args.wave or specs.get("holdout_wave", "w21")
    spec = next(w for w in specs["waves"] if w["id"] == target_wave)
    feature, actual, actual_comp = wave_actuals(spec["before_suite"],
                                                spec["after_suite"])
    wave_order = [w["id"] for w in specs["waves"]]
    prior = {w["lever"] for w in specs["waves"]
             if wave_order.index(w["id"]) < wave_order.index(spec["id"])}
    historical_future = {lid for lid, lev in levers_doc["levers"].items()
                         if lev.get("historical") is False}
    recs = recommend(model, levers_doc, feature, top_k=5, rank_by="balanced",
                     exclude=prior | historical_future)
    latency = sorted(recs, key=lambda item: -item["predicted_gain_pct"])
    latency_rank = next((i + 1 for i, item in enumerate(latency)
                         if item["lever"] == spec["lever"]), None)
    balanced_rank = next((i + 1 for i, item in enumerate(recs)
                          if item["lever"] == spec["lever"]), None)
    pred = next(item for item in recs if item["lever"] == spec["lever"])
    result = {
        "schema_version": 1,
        "holdout_wave": target_wave,
        "model_training_waves": model.get("training_waves"),
        "model_excluded_waves": model.get("excluded_waves"),
        "actual_lever": spec["lever"],
        "implemented_levers_excluded": len(prior),
        "candidate_levers": len(recs),
        "actual_benefit_pct_profile": round(actual, 3),
        "actual_benefit_pct_paired_ab": (
            round((spec["paired_ab"]["exec_old_ms"] - spec["paired_ab"]["exec_new_ms"])
                  / spec["paired_ab"]["exec_old_ms"] * 100.0, 3)
            if "paired_ab" in spec else None),
        "compile_benefit_pct_paired_ab": (
            round((spec["paired_ab"]["compile_old_ms"] - spec["paired_ab"]["compile_new_ms"])
                  / spec["paired_ab"]["compile_old_ms"] * 100.0, 3)
            if "paired_ab" in spec else None),
        "paired_ab_source": spec.get("paired_ab", {}).get("source"),
        "predicted_actual_lever_gain_pct": pred["predicted_gain_pct"],
        "prediction_error_pp": round(pred["predicted_gain_pct"] - actual, 3),
        "actual_lever_latency_rank": latency_rank,
        "actual_lever_balanced_rank": balanced_rank,
        "actual_lever_predicted_components_pct": pred["predicted_components_pct"],
        "actual_components_pct": {k: round(v, 3) for k, v in actual_comp.items()},
        "top_latency_levers": [
            {"lever": item["lever"], "predicted_gain_pct": item["predicted_gain_pct"]}
            for item in latency[:5]
        ],
        "top_balanced_levers": [
            {"lever": item["lever"], "rank_score": item["rank_score"],
             "predicted_gain_pct": item["predicted_gain_pct"]}
            for item in recs[:5]
        ],
        "checks": {
            "actual_lever_top1_latency": latency_rank == 1,
            "actual_lever_top3_latency": bool(latency_rank and latency_rank <= 3),
            "predicted_positive": pred["predicted_gain_pct"] > 0.0,
            "filter_component_error_pp": round(
                abs(pred["predicted_components_pct"].get("filter", 0.0)
                    - actual_comp.get("filter", 0.0)), 3),
        },
    }
    text = json.dumps(result, indent=2)
    if args.out:
        Path(args.out).write_text(text + "\n")
    print(text)
    return 0


def cmd_evaluate(args):
    rows = read_jsonl(args.dataset)
    levers_doc = _load_json(MODEL_DIR / "levers.json")
    excluded = set(args.exclude_wave or [])
    lam = args.lambda_value
    cv = evaluate_groups(rows, levers_doc, excluded, lam)
    print(json.dumps(cv, indent=2))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command")

    p = sub.add_parser("dataset")
    p.add_argument("--out", default=str(MODEL_DIR / "dataset.jsonl"))
    p.set_defaults(func=cmd_dataset)

    p = sub.add_parser("train")
    p.add_argument("--dataset", default=None)
    p.add_argument("--model", default=str(MODEL_DIR / "model.json"))
    p.add_argument("--metrics", default=str(MODEL_DIR / "metrics.json"))
    p.add_argument("--exclude-wave", action="append", default=None)
    p.add_argument("--lambda", dest="lambda_value", type=float,
                   default=DEFAULT_LAMBDA)
    p.add_argument("--select-lambda", nargs="?", const="auto", default=None)
    p.set_defaults(func=cmd_train)

    p = sub.add_parser("predict")
    p.add_argument("--scenario", default=None)
    p.add_argument("--features", default=None)
    p.add_argument("--model", default=str(MODEL_DIR / "model.json"))
    p.add_argument("--top", type=int, default=5)
    p.add_argument("--rank-by", default="balanced",
                   choices=["balanced", "latency", "pipeline", "cache", "mem"])
    p.add_argument("--exclude-lever", action="append", default=None)
    p.add_argument("--out", default=None)
    p.set_defaults(func=cmd_predict)

    p = sub.add_parser("regress")
    p.add_argument("--model", default=str(MODEL_DIR / "model.json"))
    p.add_argument("--wave", default=None)
    p.add_argument("--out", default=None)
    p.set_defaults(func=cmd_regress)

    p = sub.add_parser("evaluate")
    p.add_argument("--dataset", default=str(MODEL_DIR / "dataset.jsonl"))
    p.add_argument("--exclude-wave", action="append", default=None)
    p.add_argument("--lambda", dest="lambda_value", type=float,
                   default=DEFAULT_LAMBDA)
    p.set_defaults(func=cmd_evaluate)

    args = parser.parse_args(argv)
    if not getattr(args, "func", None):
        parser.print_help()
        return 2
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
