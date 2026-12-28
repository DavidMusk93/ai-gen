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
import sys
from pathlib import Path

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
DEFAULT_LAMBDA = 50.0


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
    levers = _load_json(MODEL_DIR / "levers.json")["levers"]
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


def fit_model(rows, levers_doc, excluded_waves, lam, clip=TRAIN_CLIP):
    import numpy as np
    levers = levers_doc["levers"]
    train_rows = [row for row in rows
                  if row["split"] == "train" and row["wave"] not in excluded_waves]
    feature_stats = {}
    for name in FEATURES:
        values = [float(row["features"].get(name, 0.0)) for row in train_rows]
        mean = sum(values) / len(values) if values else 0.0
        var = sum((v - mean) ** 2 for v in values) / len(values) if values else 0.0
        feature_stats[name] = (mean, math.sqrt(var) if var > 1e-12 else 1.0)
    heads = {}
    for head in HEADS:
        selected = [row for row in train_rows if row["target"] == head]
        if not selected:
            continue
        Z = []
        y = []
        weights = []
        for row in selected:
            action = action_vector(levers, row["action"])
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
    return {
        "schema_version": 1,
        "name": "aigen-optimization-advisor",
        "model_type": "bilinear_ridge",
        "features": FEATURES,
        "actions": ACTION_DIMS,
        "feature_stats": {name: {"mean": stats[0], "std": stats[1]}
                          for name, stats in feature_stats.items()},
        "heads": heads,
        "excluded_waves": sorted(excluded_waves),
        "lambda": float(lam),
        "train_clip_pct": float(clip),
        "training_waves": sorted({row["wave"] for row in train_rows
                                  if row["wave"] != "negative"}),
        "source": "docs/receipts/fullchain-opt-*/profile-suite.json",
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
    for lever_id, lever in levers.items():
        if lever_id in exclude or not lever.get("recommend", True):
            continue
        action = action_vector(levers, lever_id)
        total = predict_head(model, "total_exec", features, action)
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
    waves = sorted({row["wave"] for row in train_rows if row["wave"] != "negative"})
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
        recs = recommend(model, levers_doc, feature, top_k=5,
                         rank_by="balanced", exclude=prior)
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
        "lowo_cv": cv,
    }
    Path(args.metrics).write_text(json.dumps(metrics, indent=2) + "\n")
    print(json.dumps({"model": str(model_path), "metrics": str(args.metrics),
                      "lambda": lam, "rows": len(rows),
                      "lowo_top1": cv["top1_rate"], "lowo_top3": cv["top3_rate"],
                      "lowo_mae_pp": cv["wave_benefit_mae_pp"]}, indent=2))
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
    recs = recommend(model, levers_doc, feature, top_k=5, rank_by="balanced",
                     exclude=prior)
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
