#!/usr/bin/env python3
"""Turn full-chain node profiles into declarative optimization hypotheses.

Rules take normalized execution facts only; query and scale identifiers are
attached for reporting after matching. A rule match is an unproven hypothesis:
it never promotes a change without exact paired receipts and the framework
admission gates.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from source_identity import repository_identity

TOOL = "aigen-fullchain-opt"
SCHEMA_VERSION = 1
KIND_NAMES = {0: "scan", 1: "filter", 2: "project", 3: "join", 4: "group", 5: "topn"}
SHARE_KEYS = [f"{name}_share" for name in KIND_NAMES.values()]

ADMISSION_GATES = {
    "same_input_required": True,
    "exact_oracle_required": True,
    "quiet_core_required": True,
    "paired_rounds_required": 11,
    "query_names_in_rules": False,
    "promote_only_after_paired_receipt": True,
}


def node_facts(profile: dict) -> dict:
    nodes = profile.get("nodes", [])
    total = sum(int(node.get("elapsed_ns", 0)) for node in nodes)
    if total <= 0:
        total = max(int(profile.get("profile_execute_ns", 0)), 1)
    shares = {name: 0.0 for name in KIND_NAMES.values()}
    max_scan_rows = 0
    max_group_rows = 0
    group_rows = 0
    group_hash_rows = 0
    group_sorted_rows = 0
    join_share_ns = 0
    join_build_heavy = False
    join_host_probe_nodes = 0
    join_host_probe_rows = 0
    join_prefilter_nodes = 0
    join_prefilter_saved_rows = 0
    join_sorted_merge_nodes = 0
    join_sorted_merge_rows = 0
    join_swap_probe_rows = 0
    max_probe_over_build = 0.0
    max_probe_rows = 0
    topn_share_ns = 0
    topn_heap_rows = 0
    topn_full_rows = 0
    topn_small_limit_full = False
    selected_output_present = False
    selected_rows = 0
    fused_scan_rows = 0
    fused_filter_rows = 0
    fused_filter_output_rows = 0
    tiled_stream_scan_rows = 0
    stream_filter_rows = 0
    stream_filter_output_rows = 0
    fused_operator_rows = 0
    lazy_scan_rows = 0
    max_lazy_columns = 0
    lazy_compact_nodes = 0
    lazy_compact_rows = 0
    raw_predicate_rows = 0
    raw_candidate_rows = 0
    raw_predicate_nodes = 0
    raw_eligible_nodes = 0
    raw_eligible_rows = 0
    raw_eligible_multi_column_nodes = 0
    raw_columns_max = 0
    runtime_filter_nodes = 0
    runtime_filter_rows = 0
    string_kernel_nodes = 0
    string_kernel_rows = 0
    filter_host_range_nodes = 0
    filter_host_range_rows = 0
    filter_host_compare_simd_nodes = 0
    filter_host_compare_simd_rows = 0
    join_domain_nodes = 0
    join_domain_rows = 0
    group_domain_nodes = 0
    group_domain_rows = 0
    group_host_nodes = 0
    group_host_rows = 0
    string_short_circuit_nodes = 0
    string_short_circuit_rows = 0
    fanout_scan_rows = 0
    max_fanout_branches = 0
    multi_consumer_scan_rows = 0
    skipped_column_slots = 0
    dead_column_scan_rows = 0
    max_node_share = 0.0
    max_node_kind = "none"
    for node in nodes:
        kind = KIND_NAMES.get(int(node.get("kind", -1)), "other")
        elapsed = int(node.get("elapsed_ns", 0))
        share = elapsed / total if total else 0.0
        if kind in shares:
            shares[kind] += share
        if share > max_node_share:
            max_node_share = share
            max_node_kind = kind
        input_rows = int(node.get("input_rows", 0))
        output_rows = int(node.get("output_rows", 0))
        mode = int(node.get("mode", 0))
        fused = int(node.get("fused", 0))
        if kind == "scan":
            max_scan_rows = max(max_scan_rows, output_rows)
            if mode == 1:
                fused_scan_rows += output_rows
            elif mode == 2:
                tiled_stream_scan_rows += output_rows
            if int(node.get("lazy", 0)):
                lazy_scan_rows += int(node.get("lazy_rows", 0))
                max_lazy_columns = max(max_lazy_columns,
                                       int(node.get("lazy_columns", 0)))
                if int(node.get("lazy_compact", 0)):
                    lazy_compact_nodes += 1
                    lazy_compact_rows += int(node.get("lazy_rows", 0))
            if int(node.get("raw_predicate", 0)):
                raw_predicate_nodes += 1
                raw_predicate_rows += int(node.get("raw_rows", 0))
                raw_candidate_rows += int(node.get("raw_candidates", 0))
            if int(node.get("scan_runtime_filter", 0)):
                runtime_filter_nodes += 1
                runtime_filter_rows += output_rows
            if int(node.get("raw_eligible", 0)):
                raw_eligible_nodes += 1
                raw_eligible_rows += output_rows
                raw_columns = int(node.get("raw_columns", 0))
                raw_columns_max = max(raw_columns_max, raw_columns)
                if raw_columns >= 2:
                    raw_eligible_multi_column_nodes += 1
            consumers = int(node.get("consumers", 0))
            branches = int(node.get("branches", 0))
            if consumers > 1:
                multi_consumer_scan_rows += output_rows
            if branches > 1:
                fanout_scan_rows += output_rows
                max_fanout_branches = max(max_fanout_branches, branches)
            skipped_columns = int(node.get("skipped_columns", 0))
            if skipped_columns > 0:
                skipped_column_slots += skipped_columns
                dead_column_scan_rows += output_rows
        elif kind == "filter":
            if int(node.get("selected_output", 0)):
                selected_output_present = True
                selected_rows += output_rows
            if mode == 2:
                fused_filter_rows += input_rows
                fused_filter_output_rows += output_rows
            elif mode == 3:
                stream_filter_rows += input_rows
                stream_filter_output_rows += output_rows
            elif mode == 4:
                string_kernel_nodes += 1
                string_kernel_rows += input_rows
            if int(node.get("string_short_circuit", 0)):
                string_short_circuit_nodes += 1
                string_short_circuit_rows += input_rows
            if int(node.get("filter_host_range", 0)):
                filter_host_range_nodes += 1
                filter_host_range_rows += input_rows
            if int(node.get("filter_host_compare_simd", 0)):
                filter_host_compare_simd_nodes += 1
                filter_host_compare_simd_rows += input_rows
        if kind in ("join", "group") and fused:
            fused_operator_rows += input_rows
        if kind == "join":
            join_share_ns += elapsed
            if int(node.get("join_domain", 0)):
                join_domain_nodes += 1
                join_domain_rows += input_rows
            build_rows = int(node.get("build_rows", 0))
            probe_rows = int(node.get("probe_rows", 0))
            if build_rows and probe_rows > build_rows:
                max_probe_over_build = max(max_probe_over_build,
                                           probe_rows / build_rows)
            if build_rows > probe_rows:
                join_build_heavy = True
            if int(node.get("join_host_probe", 0)):
                join_host_probe_nodes += 1
                join_host_probe_rows += probe_rows
            if int(node.get("join_prefilter", 0)):
                join_prefilter_nodes += 1
                join_prefilter_saved_rows += int(
                    node.get("join_prefilter_saved_rows", 0))
            if int(node.get("join_sorted_merge", 0)):
                join_sorted_merge_nodes += 1
                join_sorted_merge_rows += probe_rows
            if mode == 2:
                join_swap_probe_rows += probe_rows
            max_probe_rows = max(max_probe_rows, probe_rows)
        elif kind == "group":
            max_group_rows = max(max_group_rows, input_rows)
            group_rows += input_rows
            if int(node.get("mode", 0)) == 1:
                group_sorted_rows += input_rows
            else:
                group_hash_rows += input_rows
            if int(node.get("group_domain", 0)):
                group_domain_nodes += 1
                group_domain_rows += input_rows
            if int(node.get("group_host", 0)):
                group_host_nodes += 1
                group_host_rows += input_rows
        elif kind == "topn":
            topn_share_ns += elapsed
            mode = int(node.get("mode", 0))
            limit = int(node.get("limit", 0))
            if mode == 1:
                topn_heap_rows += input_rows
            else:
                topn_full_rows += input_rows
                if input_rows and 0 < limit <= 1024 and input_rows >= limit * 4:
                    topn_small_limit_full = True
    compile_ns = int(profile.get("compile_ns", 0))
    execute_ns = int(profile.get("execute_ns", 0))
    sink_ns = int(profile.get("sink_ns", 0))
    wall = compile_ns + execute_ns + sink_ns
    facts = {f"{name}_share": shares[name] for name in KIND_NAMES.values()}
    facts.update({
        "total_node_ns": total,
        "node_count": len(nodes),
        "compile_share": compile_ns / wall if wall else 0.0,
        "sink_share": sink_ns / wall if wall else 0.0,
        "max_scan_rows": max_scan_rows,
        "max_group_rows": max_group_rows,
        "group_rows": group_rows,
        "group_hash_rows": group_hash_rows,
        "group_sorted_rows": group_sorted_rows,
        "group_hash_share": group_hash_rows / group_rows if group_rows else 0.0,
        "group_domain_nodes": group_domain_nodes,
        "group_domain_rows": group_domain_rows,
        "group_domain_present": group_domain_nodes > 0,
        "group_host_nodes": group_host_nodes,
        "group_host_rows": group_host_rows,
        "group_host_present": group_host_nodes > 0,
        "join_share_ns": join_share_ns,
        "join_build_heavy": join_build_heavy,
        "join_host_probe_nodes": join_host_probe_nodes,
        "join_host_probe_rows": join_host_probe_rows,
        "join_host_probe_present": join_host_probe_nodes > 0,
        "join_prefilter_nodes": join_prefilter_nodes,
        "join_prefilter_saved_rows": join_prefilter_saved_rows,
        "join_prefilter_present": join_prefilter_nodes > 0,
        "join_sorted_merge_nodes": join_sorted_merge_nodes,
        "join_sorted_merge_rows": join_sorted_merge_rows,
        "join_sorted_merge_present": join_sorted_merge_nodes > 0,
        "join_swap_probe_rows": join_swap_probe_rows,
        "join_swap_present": join_swap_probe_rows > 0,
        "join_domain_nodes": join_domain_nodes,
        "join_domain_rows": join_domain_rows,
        "join_domain_present": join_domain_nodes > 0,
        "max_join_probe_over_build": max_probe_over_build,
        "max_join_probe_rows": max_probe_rows,
        "topn_heap_rows": topn_heap_rows,
        "topn_full_rows": topn_full_rows,
        "topn_small_limit_full": topn_small_limit_full,
        "selected_output_present": selected_output_present,
        "selected_rows": selected_rows,
        "fused_scan_rows": fused_scan_rows,
        "fused_filter_rows": fused_filter_rows,
        "fused_filter_output_rows": fused_filter_output_rows,
        "fused_filter_present": fused_filter_rows > 0,
        "tiled_stream_scan_rows": tiled_stream_scan_rows,
        "stream_filter_rows": stream_filter_rows,
        "stream_filter_output_rows": stream_filter_output_rows,
        "fused_operator_rows": fused_operator_rows,
        "tiled_operator_present": tiled_stream_scan_rows > 0,
        "lazy_scan_rows": lazy_scan_rows,
        "max_lazy_columns": max_lazy_columns,
        "lazy_payload_present": lazy_scan_rows > 0,
        "lazy_compact_nodes": lazy_compact_nodes,
        "lazy_compact_rows": lazy_compact_rows,
        "lazy_compact_present": lazy_compact_nodes > 0,
        "raw_predicate_rows": raw_predicate_rows,
        "raw_candidate_rows": raw_candidate_rows,
        "raw_predicate_nodes": raw_predicate_nodes,
        "raw_predicate_present": raw_predicate_nodes > 0,
        "raw_eligible_nodes": raw_eligible_nodes,
        "raw_eligible_rows": raw_eligible_rows,
        "raw_eligible_multi_column_nodes": raw_eligible_multi_column_nodes,
        "raw_columns_max": raw_columns_max,
        "runtime_filter_nodes": runtime_filter_nodes,
        "runtime_filter_rows": runtime_filter_rows,
        "runtime_filter_present": runtime_filter_nodes > 0,
        "string_kernel_nodes": string_kernel_nodes,
        "string_kernel_rows": string_kernel_rows,
        "filter_host_range_nodes": filter_host_range_nodes,
        "filter_host_range_rows": filter_host_range_rows,
        "filter_host_range_present": filter_host_range_nodes > 0,
        "filter_host_compare_simd_nodes": filter_host_compare_simd_nodes,
        "filter_host_compare_simd_rows": filter_host_compare_simd_rows,
        "filter_host_compare_simd_present": filter_host_compare_simd_nodes > 0,
        "string_short_circuit_nodes": string_short_circuit_nodes,
        "string_short_circuit_rows": string_short_circuit_rows,
        "string_short_circuit_present": string_short_circuit_nodes > 0,
        "string_kernel_present": string_kernel_nodes > 0,
        "fanout_scan_rows": fanout_scan_rows,
        "max_fanout_branches": max_fanout_branches,
        "multi_consumer_scan_rows": multi_consumer_scan_rows,
        "fanout_present": fanout_scan_rows > 0,
        "skipped_column_slots": skipped_column_slots,
        "dead_column_scan_rows": dead_column_scan_rows,
        "dead_column_pruned_present": dead_column_scan_rows > 0,
        "max_node_share": max_node_share,
        "max_node_kind": max_node_kind,
    })
    return facts


def aggregate_facts(profiles: list[dict]) -> dict:
    synthetic = {"nodes": [], "compile_ns": 0, "execute_ns": 0, "sink_ns": 0}
    total_rows = 0
    group_rows = 0
    group_sorted_rows = 0
    selected_output = False
    max_probe_over_build = 0.0
    max_probe_rows = 0
    max_scan_rows = 0
    max_group_rows = 0
    topn_heap_rows = 0
    topn_full_rows = 0
    topn_small_limit_full = False
    join_build_heavy = False
    for profile in profiles:
        synthetic["nodes"].extend(profile.get("nodes", []))
        synthetic["compile_ns"] += int(profile.get("compile_ns", 0))
        synthetic["execute_ns"] += int(profile.get("execute_ns", 0))
        synthetic["sink_ns"] += int(profile.get("sink_ns", 0))
        facts = node_facts(profile)
        total_rows += 1
        group_rows += int(facts["group_rows"])
        group_sorted_rows += int(facts["group_sorted_rows"])
        selected_output = selected_output or bool(facts["selected_output_present"])
        max_probe_over_build = max(max_probe_over_build,
                                   float(facts["max_join_probe_over_build"]))
        max_probe_rows = max(max_probe_rows, int(facts["max_join_probe_rows"]))
        max_scan_rows = max(max_scan_rows, int(facts["max_scan_rows"]))
        max_group_rows = max(max_group_rows, int(facts["max_group_rows"]))
        join_build_heavy = join_build_heavy or bool(facts["join_build_heavy"])
        topn_heap_rows += int(facts["topn_heap_rows"])
        topn_full_rows += int(facts["topn_full_rows"])
        topn_small_limit_full = (topn_small_limit_full or
                                 bool(facts["topn_small_limit_full"]))
    facts = node_facts(synthetic)
    facts.update({
        "group_rows": group_rows,
        "group_sorted_rows": group_sorted_rows,
        "selected_output_present": selected_output,
        "max_join_probe_over_build": max_probe_over_build,
        "max_join_probe_rows": max_probe_rows,
        "max_scan_rows": max_scan_rows,
        "max_group_rows": max_group_rows,
        "join_build_heavy": join_build_heavy,
        "topn_heap_rows": topn_heap_rows,
        "topn_full_rows": topn_full_rows,
        "topn_small_limit_full": topn_small_limit_full,
        "scenario_count": total_rows,
    })
    return facts


def _scan_filter_score(facts: dict) -> float:
    return facts["scan_share"] + facts["filter_share"]


def _group_score(facts: dict) -> float:
    return facts["group_share"] * facts["group_hash_share"]


def _join_score(facts: dict) -> float:
    return facts["join_share"]


def _topn_score(facts: dict) -> float:
    return facts["topn_share"]


def _compile_score(facts: dict) -> float:
    return facts["compile_share"]


RULES = [
    {
        "id": "source_tiled_scan_filter_fusion",
        "kind": "candidate",
        "description": "Source scan plus filter dominates without fusion; consider tiled scan/filter fusion so rejected rows never materialize columns.",
        "lever": "tiled source scan/filter fusion",
        "when": lambda f: (_scan_filter_score(f) >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           f["filter_share"] >= 0.02 and
                           f["fused_filter_rows"] == 0 and
                           f["tiled_stream_scan_rows"] == 0 and
                           f["string_kernel_rows"] == 0),
        "score": lambda f: _scan_filter_score(f) * 0.5,
    },
    {
        "id": "scan_tiled_operator_fusion",
        "kind": "candidate",
        "description": "Raw scan remains dominant after filter fusion or has no selective filter; consider streaming tiles directly into downstream operators.",
        "lever": "tiled scan to downstream operator streaming",
        "when": lambda f: (f["scan_share"] >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           f["tiled_stream_scan_rows"] == 0 and
                           (f["fused_filter_rows"] > 0 or
                            f["filter_share"] < 0.02)),
        "score": lambda f: f["scan_share"] * 0.5,
    },
    {
        "id": "scan_multi_consumer_fusion",
        "kind": "candidate",
        "description": "A dominant scan feeds multiple consumers without tiled fan-out; consider sharing one raw parse across branch pipelines.",
        "lever": "multi-consumer scan fan-out streaming",
        "when": lambda f: (f["scan_share"] >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           f["multi_consumer_scan_rows"] > 0 and
                           f["fanout_scan_rows"] == 0),
        "score": lambda f: f["scan_share"] * 0.5,
    },
    {
        "id": "scan_runtime_join_filter",
        "kind": "candidate",
        "description": "Selective chain joins decode every probe row; consider a join-key membership bitmap pushed into the raw scan.",
        "lever": "runtime join-key scan filter",
        "when": lambda f: (f["scan_share"] >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           not f["runtime_filter_present"]),
        "score": lambda f: f["scan_share"] * 0.5,
    },
    {
        "id": "scan_raw_predicate_pushdown",
        "kind": "candidate",
        "description": "Selective multi-column predicates still parse typed columns for every row; consider raw-domain predicate filtering before typed decoding.",
        "lever": "raw-domain predicate pushdown",
        "when": lambda f: (f["scan_share"] >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           not f["raw_predicate_present"] and
                           f["raw_eligible_multi_column_nodes"] > 0 and
                           ((f["fused_filter_rows"] > 0 and
                             f["fused_filter_output_rows"] * 2 <=
                             f["fused_filter_rows"]) or
                            (f["stream_filter_rows"] > 0 and
                             f["stream_filter_output_rows"] * 2 <=
                             f["stream_filter_rows"]))),
        "score": lambda f: f["scan_share"] * 0.55,
    },
    {
        "id": "filter_string_like_kernel",
        "kind": "candidate",
        "description": "String-heavy filter still uses generic row-at-a-time evaluation; consider pattern-shaped host word/SIMD kernels, short-circuit routing or an optional search index.",
        "lever": "pattern-shaped string filter routing",
        "when": lambda f: (f["filter_share"] >= 0.25 and
                           f["selected_output_present"] and
                           not f["string_kernel_present"] and
                           not f["string_short_circuit_present"]),
        "score": lambda f: f["filter_share"] * 0.6,
    },
    {
        "id": "scan_payload_late_materialization",
        "kind": "candidate",
        "description": "Selective fused filters still decode payload columns for every row; consider deferring payload decode until after selection.",
        "lever": "lazy payload column decoding",
        "when": lambda f: (f["scan_share"] >= 0.45 and
                           f["max_scan_rows"] >= 1000000 and
                           f["lazy_scan_rows"] == 0 and
                           not f["raw_predicate_present"] and
                           ((f["fused_filter_rows"] > 0 and
                             f["fused_filter_output_rows"] * 2 <=
                             f["fused_filter_rows"]) or
                            (f["stream_filter_rows"] > 0 and
                             f["stream_filter_output_rows"] * 2 <=
                             f["stream_filter_rows"]))),
        "score": lambda f: f["scan_share"] * 0.5,
    },
    {
        "id": "group_compact_state_layout",
        "kind": "candidate",
        "description": "Hash group is a large share; consider compact group state/AoS accumulators or key-domain specialization.",
        "lever": "compact group state and key-domain layout",
        "when": lambda f: (f["group_share"] >= 0.12 and
                           f["group_hash_share"] >= 0.5 and
                           f["max_group_rows"] >= 100000 and
                           f["group_domain_rows"] + f["group_host_rows"] <
                           f["group_hash_rows"]),
        "score": _group_score,
    },
    {
        "id": "small_build_domain_probe",
        "kind": "candidate",
        "description": "Join probes a much larger input than its build side; consider a dense/small build domain and direct probe kernel.",
        "lever": "small build-domain probe",
        "when": lambda f: (f["join_share"] >= 0.05 and
                           f["max_join_probe_over_build"] >= 4.0 and
                           f["max_join_probe_rows"] >= 1000000),
        "score": _join_score,
    },
    {
        "id": "join_sorted_stream_merge",
        "kind": "candidate",
        "description": "Hot single-key joins stream large ordered inputs; consider a sort-merge cursor for sorted unique builds and sorted semi/anti membership probes.",
        "lever": "ordered streaming join merge",
        "when": lambda f: (f["join_share"] >= 0.05 and
                           f["max_join_probe_rows"] >= 1000000 and
                           not f["join_sorted_merge_present"]),
        "score": _join_score,
    },
    {
        "id": "join_build_probe_layout",
        "kind": "candidate",
        "description": "Balanced or build-heavy joins remain hot; consider columnar build/probe kernels and selected-row compaction.",
        "lever": "join build/probe kernel layout",
        "when": lambda f: (f["join_share"] >= 0.08 and
                           f["max_join_probe_over_build"] < 4.0 and
                           f["join_build_heavy"]),
        "score": _join_score,
    },
    {
        "id": "topn_bounded_heap",
        "kind": "candidate",
        "description": "Full top-N sort runs with a small limit; admit bounded heap selection under the policy module.",
        "lever": "bounded top-k heap selection",
        "when": lambda f: bool(f["topn_small_limit_full"]),
        "score": _topn_score,
    },
    {
        "id": "codegen_compile_budget",
        "kind": "candidate",
        "description": "JIT preparation is a large share of wall time; consider template sharing or selective optimization gates.",
        "lever": "codegen template/compile budget",
        "when": lambda f: f["compile_share"] >= 0.10,
        "score": _compile_score,
    },
    {
        "id": "shared_selection_filter",
        "kind": "regime",
        "description": "Filter outputs carry a physical-row selection that downstream operators reuse.",
        "lever": "selection vector shared buffer",
        "when": lambda f: bool(f["selected_output_present"]),
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_filter_fused",
        "kind": "regime",
        "description": "Tiled scan/filter fusion evaluates predicates on cache-hot tile buffers and compacts selected rows into dense output.",
        "lever": "tiled source scan/filter fusion",
        "when": lambda f: f["fused_filter_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_tiled_operator_fused",
        "kind": "regime",
        "description": "Tiled raw scan tiles stream through filters directly into group or join-probe kernels without materializing full scan columns.",
        "lever": "tiled scan to downstream operator streaming",
        "when": lambda f: f["tiled_stream_scan_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_lazy_payload_fused",
        "kind": "regime",
        "description": "Selective fused filters defer payload column decoding to surviving rows after the sample tile.",
        "lever": "lazy payload column decoding",
        "when": lambda f: f["lazy_scan_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_lazy_compact_offsets",
        "kind": "regime",
        "description": "Low-selectivity lazy scans record row start offsets instead of per-row slices and decode selected fields from mapped text in one pass.",
        "lever": "compact lazy row-offset materialization",
        "when": lambda f: f["lazy_compact_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "runtime_join_filter_routed",
        "kind": "regime",
        "description": "Selective chain join scans attach a bounded join-key membership bitmap to raw row filtering before payload decode.",
        "lever": "runtime join-key scan filter",
        "when": lambda f: f["runtime_filter_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_raw_predicate_fused",
        "kind": "regime",
        "description": "Raw-domain flat predicates filter input rows before typed decoding and validation of kept rows.",
        "lever": "raw-domain predicate pushdown",
        "when": lambda f: f["raw_predicate_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "filter_string_short_circuit_routed",
        "kind": "regime",
        "description": "Boolean AND/OR with string-bearing operands on both sides short-circuits when the avoided string evaluation exceeds branch cost.",
        "lever": "cost-gated boolean short-circuit routing",
        "when": lambda f: f["string_short_circuit_nodes"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "filter_host_range_routed",
        "kind": "regime",
        "description": "Same-column numeric/date range predicates compile to a host bound filter kernel with an SSE2 mask loop for 32-bit columns and a scalar loop for wide or selected rows.",
        "lever": "host numeric range filter kernels",
        "when": lambda f: f["filter_host_range_nodes"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "filter_host_compare_simd_routed",
        "kind": "regime",
        "description": "Single-leaf int32 numeric/date comparisons compile to a host SSE2 compare mask loop for constant or column operands and skip generated kernels.",
        "lever": "host SSE2 scalar comparison filters",
        "when": lambda f: f["filter_host_compare_simd_nodes"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "string_like_kernel_routed",
        "kind": "regime",
        "description": "Simple LIKE filters route to a host word/SIMD column kernel; selective unanchored literals scan contiguous bytes after data-sampled anchor selection.",
        "lever": "pattern-shaped string filter routing",
        "when": lambda f: f["string_kernel_nodes"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_fanout_fused",
        "kind": "regime",
        "description": "One tiled scan parse feeds multiple consumer branches into persistent group states.",
        "lever": "multi-consumer scan fan-out streaming",
        "when": lambda f: f["fanout_scan_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_dead_column_pruned",
        "kind": "regime",
        "description": "Plan liveness skipped unused scan columns at the raw reader boundary.",
        "lever": "dead column projection pruning",
        "when": lambda f: f["dead_column_scan_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "scan_join_build_swapped",
        "kind": "regime",
        "description": "Semi/anti join chains stream the larger right scan into a probe kernel and build on the left input.",
        "lever": "semi/anti join build-side swap with streamed probe",
        "when": lambda f: f["join_swap_probe_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "sorted_group_sequential",
        "kind": "regime",
        "description": "Monotonic single integer group keys use the hash-free sequential group path.",
        "lever": "sorted sequential group kernel",
        "when": lambda f: f["group_sorted_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "bounded_topk_heap_admitted",
        "kind": "regime",
        "description": "Small-limit top-N uses the bounded heap policy path.",
        "lever": "bounded top-k heap selection",
        "when": lambda f: f["topn_heap_rows"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "join_dense_domain_probed",
        "kind": "regime",
        "description": "Build-dominant single integer/date join keys with dense span use direct domain arrays and host copy instead of hash chains.",
        "lever": "dense-domain direct join probe",
        "when": lambda f: f["join_domain_nodes"] > 0,
        "score": lambda f: 0.0,
    },
    {
        "id": "join_sorted_merge_routed",
        "kind": "regime",
        "description": "Single-key inner and semi/anti joins with sorted unique build keys and non-decreasing probe keys stream through a merge cursor without hash build or probe arrays.",
        "lever": "ordered streaming join merge",
        "when": lambda f: f["join_sorted_merge_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "join_host_probe_routed",
        "kind": "regime",
        "description": "Single fixed-width inner joins sample probe matches and run a host hash-probe kernel with grouped-width copies when matches are sparse, keeping generated probes otherwise.",
        "lever": "sampled host join probe",
        "when": lambda f: f["join_host_probe_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "join_probe_prefilter_routed",
        "kind": "regime",
        "description": "Build-heavy inner joins with at least 2x probe/build skew compact the right build input through a probe-key hash bitmap before hash build.",
        "lever": "probe-key build-side prefilter",
        "when": lambda f: f["join_prefilter_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "probe_heavy_join_buckets",
        "kind": "regime",
        "description": "Probe-heavy joins keep wider bucket tables to protect lookup chains.",
        "lever": "conditional join bucket sizing",
        "when": lambda f: f["max_join_probe_over_build"] >= 4.0,
        "score": lambda f: 0.0,
    },
    {
        "id": "group_dense_domain_routed",
        "kind": "regime",
        "description": "Single integer/date group keys with a dense bounded domain map directly to group ids.",
        "lever": "dense-domain direct group slots",
        "when": lambda f: f["group_domain_present"],
        "score": lambda f: 0.0,
    },
    {
        "id": "group_host_kernel_routed",
        "kind": "regime",
        "description": "Column-key groups with direct column/count aggregates run on host kernels and skip generated group functions.",
        "lever": "host column-key group kernel",
        "when": lambda f: f["group_host_present"],
        "score": lambda f: 0.0,
    },
]


RULE_DISPOSITIONS = {
    "source_tiled_scan_filter_fusion": {
        "status": "closed_by_refinement",
        "decision": "Generic tiled scan/filter fusion and host string/filter kernels cover blended scan/filter shapes, including same-column numeric range predicates.",
        "evidence": "scan_filter_fused, string_like_kernel_routed and filter_host_range_routed regimes; string-kernel rows excluded and host numeric range filters cover same-column bound pairs.",
    },
    "scan_tiled_operator_fusion": {
        "status": "closed_by_measurement",
        "decision": "Tiled scan-to-operator streaming is admitted for multi-operator chains; remaining one-pass scans already fuse filters or raw pushdown.",
        "evidence": "scan_tiled_operator_fused regime on streaming chains; one-pass tile chaining adds state without reuse, and single-column raw admission regressed.",
    },
    "scan_multi_consumer_fusion": {
        "status": "closed_by_measurement",
        "decision": "Existing scan fan-out covers multi-branch group chains; remaining multi-consumer shapes are independent operator chains.",
        "evidence": "scan_fanout_fused regime; no paired positive evidence for sharing parse across unrelated chains.",
    },
    "scan_runtime_join_filter": {
        "status": "implemented",
        "decision": "Inner and semi/anti chain joins with at least 32 build rows and at least 16x probe/build skew against a bounded I32 build key domain attach a join-key membership bitmap to the raw filtered scan, skipping payload decode for rejected rows while keeping exact typed filters and joins for kept rows.",
        "evidence": "runtime_join_filter_routed regime; W33 paired evidence routes q4/q8/q9/q3/q10 chain scans, W34 raises skew guard to 16x so q7 stays typed, and W35 lowers the build minimum to 32 so q18's 57-row filtered build filters its 1.5M-row orders scan.",
    },
    "scan_raw_predicate_pushdown": {
        "status": "implemented",
        "decision": "Raw-domain flat numeric/date conjunctions are admitted before typed decode whenever the profile shape is eligible with >=2 predicate columns and <=50% sample; non-eligible string/OR shapes and rejected single-column date shapes stay on typed paths.",
        "evidence": "scan_raw_predicate_fused regime admits eligible multi-column shapes; raw_eligible/raw_columns profile facts gate the candidate rule, and single-column date admission regressed q14/q15.",
    },
    "filter_string_like_kernel": {
        "status": "closed_by_refinement",
        "decision": "Simple LIKE filters route to host word/anchor kernels and string-bearing boolean predicates use cost-gated short-circuiting.",
        "evidence": "string_like_kernel_routed and filter_string_short_circuit_routed regimes; small-filter branch cost rejected.",
    },
    "scan_payload_late_materialization": {
        "status": "implemented",
        "decision": "Selective fused filters defer non-predicate numeric payload decode until after row selection; low-selectivity scans use compact row offsets instead of per-row slices while higher-selectivity scans keep slice lazy.",
        "evidence": "scan_lazy_payload_fused and scan_lazy_compact_offsets regimes; candidate rule excludes raw/lazy rows.",
    },
    "group_compact_state_layout": {
        "status": "implemented_partial",
        "decision": "Dense single integer/date domains map directly to group ids, column-key groups with direct column/count aggregates run on host kernels, sorted single-key runs keep active aggregates in registers and flush once per key change, and dense direct accumulators prefetch future cells with non-temporal hints.",
        "evidence": "group_dense_domain_routed, sorted_group_sequential and group_host_kernel_routed regimes; W29 paired evidence: q17/q21 dense and sorted host group nodes reduce dependent output traffic and cache pollution while all 44 raw mirrors stay exact.",
    },
    "small_build_domain_probe": {
        "status": "implemented_partial",
        "decision": "Build-dominant dense join keys use direct arrays; probe-heavy sparse single fixed-width inner joins with bounded domains (build >= 4096, probe >= 4x build, span <= 1M, leading sample matches <= 1/3) use direct heads/next probes in both normal and chain joins with grouped-width copies; dense or wide probes keep host hash or generated kernels.",
        "evidence": "join_dense_domain_probed and join_host_probe_routed regimes; W30 paired evidence routes q3/q8/q9 bounded-domain joins through direct probes with sample rejection and exact oracle.",
    },
    "join_sorted_stream_merge": {
        "status": "implemented",
        "decision": "Single fixed-width inner joins with strictly increasing unique builds and non-decreasing probes, plus sorted semi/anti membership joins, stream through a merge cursor without hash build or probe arrays; unsorted probes abort to the existing lane path.",
        "evidence": "join_sorted_merge_routed regime; W31 paired evidence routes q5/q3/q7/q12/q10 inner joins and W32 routes q4/q20 sorted semi swaps through cursor merges with exact oracle.",
    },
    "join_build_probe_layout": {
        "status": "implemented_partial",
        "decision": "Build-heavy inner joins with at least 2x probe/build skew prefilter the right build input through a probe-key hash bitmap and compact surviving rows before hash build; balanced and dense-direct shapes keep existing paths.",
        "evidence": "join_probe_prefilter_routed regime and W28 paired evidence: q9/q21/q12/q8/q17/q18 join nodes shrink build rows and stay exact.",
    },
    "topn_bounded_heap": {
        "status": "implemented",
        "decision": "Small-limit top-N uses bounded heap selection and full sort caches mixed keys.",
        "evidence": "bounded_topk_heap_admitted regime; cached top-N key comparison handles full-sort shapes.",
    },
    "codegen_compile_budget": {
        "status": "deferred_bounded",
        "decision": "Host-only joins, host string routing and host column-key group kernels cut preparation; remaining filter/expression-group JIT stays bounded and lazy compilation is not admitted.",
        "evidence": "Host-only join and group kernel skips reduced q16 compile to about 11 ms; residual compile has no paired positive lazy-compile receipt.",
    },
}

TERMINAL_DISPOSITIONS = frozenset({
    "implemented",
    "implemented_partial",
    "rejected",
    "closed_by_measurement",
    "closed_by_refinement",
    "deferred_bounded",
})


def catalog() -> list[dict]:
    return [{
        "id": rule["id"],
        "kind": rule["kind"],
        "description": rule["description"],
        "lever": rule["lever"],
    } for rule in RULES]


def match_rules(facts: dict) -> tuple[list[str], list[dict]]:
    """Return matched regimes and ranked candidate hypotheses for generic facts."""
    facts = {key: value for key, value in facts.items()
             if key not in ("query", "scale")}
    regimes = []
    candidates = []
    for rule in RULES:
        if not rule["when"](facts):
            continue
        if rule["kind"] == "regime":
            regimes.append(rule["id"])
        else:
            disposition = RULE_DISPOSITIONS.get(rule["id"], {
                "status": "open",
                "decision": "Unclassified candidate rule.",
                "evidence": "No terminal disposition recorded.",
            })
            candidates.append({
                "rule": rule["id"],
                "lever": rule["lever"],
                "description": rule["description"],
                "disposition": disposition["status"],
                "score": round(float(rule["score"](facts)), 6),
                "evidence": {
                    "scan_share": round(float(facts["scan_share"]), 6),
                    "filter_share": round(float(facts["filter_share"]), 6),
                    "join_share": round(float(facts["join_share"]), 6),
                    "group_share": round(float(facts["group_share"]), 6),
                    "topn_share": round(float(facts["topn_share"]), 6),
                    "compile_share": round(float(facts["compile_share"]), 6),
                    "group_hash_share": round(float(facts["group_hash_share"]), 6),
                    "max_join_probe_over_build": round(
                        float(facts["max_join_probe_over_build"]), 6),
                    "fused_filter_rows": int(facts["fused_filter_rows"]),
                    "fused_filter_output_rows": int(
                        facts["fused_filter_output_rows"]),
                    "tiled_stream_scan_rows": int(
                        facts["tiled_stream_scan_rows"]),
                    "stream_filter_rows": int(facts["stream_filter_rows"]),
                    "stream_filter_output_rows": int(
                        facts["stream_filter_output_rows"]),
                    "fused_operator_rows": int(facts["fused_operator_rows"]),
                    "join_swap_probe_rows": int(
                        facts["join_swap_probe_rows"]),
                    "lazy_scan_rows": int(facts["lazy_scan_rows"]),
                    "max_lazy_columns": int(facts["max_lazy_columns"]),
                    "lazy_compact_nodes": int(facts["lazy_compact_nodes"]),
                    "lazy_compact_rows": int(facts["lazy_compact_rows"]),
                    "join_host_probe_nodes": int(
                        facts["join_host_probe_nodes"]),
                    "join_host_probe_rows": int(facts["join_host_probe_rows"]),
                    "join_prefilter_nodes": int(
                        facts["join_prefilter_nodes"]),
                    "join_prefilter_saved_rows": int(
                        facts["join_prefilter_saved_rows"]),
                    "join_sorted_merge_nodes": int(
                        facts["join_sorted_merge_nodes"]),
                    "join_sorted_merge_rows": int(
                        facts["join_sorted_merge_rows"]),
                    "fanout_scan_rows": int(facts["fanout_scan_rows"]),
                    "max_fanout_branches": int(
                        facts["max_fanout_branches"]),
                    "multi_consumer_scan_rows": int(
                        facts["multi_consumer_scan_rows"]),
                    "skipped_column_slots": int(
                        facts["skipped_column_slots"]),
                    "dead_column_scan_rows": int(
                        facts["dead_column_scan_rows"]),
                    "raw_predicate_rows": int(facts["raw_predicate_rows"]),
                    "raw_candidate_rows": int(facts["raw_candidate_rows"]),
                    "raw_eligible_nodes": int(facts["raw_eligible_nodes"]),
                    "raw_eligible_rows": int(facts["raw_eligible_rows"]),
                    "raw_eligible_multi_column_nodes": int(
                        facts["raw_eligible_multi_column_nodes"]),
                    "raw_columns_max": int(facts["raw_columns_max"]),
                    "runtime_filter_nodes": int(
                        facts["runtime_filter_nodes"]),
                    "runtime_filter_rows": int(
                        facts["runtime_filter_rows"]),
                    "string_kernel_nodes": int(facts["string_kernel_nodes"]),
                    "string_kernel_rows": int(facts["string_kernel_rows"]),
                    "join_domain_nodes": int(facts["join_domain_nodes"]),
                    "join_domain_rows": int(facts["join_domain_rows"]),
                    "group_domain_nodes": int(facts["group_domain_nodes"]),
                    "group_domain_rows": int(facts["group_domain_rows"]),
                    "group_host_nodes": int(facts["group_host_nodes"]),
                    "group_host_rows": int(facts["group_host_rows"]),
                    "string_short_circuit_nodes": int(
                        facts["string_short_circuit_nodes"]),
                    "string_short_circuit_rows": int(
                        facts["string_short_circuit_rows"]),
                    "filter_host_range_nodes": int(
                        facts["filter_host_range_nodes"]),
                    "filter_host_range_rows": int(
                        facts["filter_host_range_rows"]),
                    "filter_host_compare_simd_nodes": int(
                        facts["filter_host_compare_simd_nodes"]),
                    "filter_host_compare_simd_rows": int(
                        facts["filter_host_compare_simd_rows"]),
                },
            })
    candidates.sort(key=lambda item: (-item["score"], item["rule"]))
    return regimes, candidates


def build_plan(suite: dict, receipts: dict | None = None) -> dict:
    cases = suite.get("cases", [])
    receipts = receipts or {}
    profiles = []
    scenarios = []
    global_hypotheses = []
    for case in cases:
        profile = case.get("profile", {})
        profiles.append(profile)
        facts = node_facts(profile)
        key = f"{case.get('query', '')}/{case.get('scale', '')}"
        ratio = None
        if key in receipts:
            ratio = receipts[key].get("aigen_over_duckdb")
        regimes, candidates = match_rules(dict(facts, query=case.get("query"),
                                               scale=case.get("scale")))
        scenarios.append({
            "case": key,
            "query": case.get("query"),
            "scale": case.get("scale"),
            "paired_ratio": ratio,
            "facts": facts,
            "regimes": regimes,
            "candidates": candidates,
        })
        for candidate in candidates:
            item = dict(candidate)
            item["scope"] = key
            global_hypotheses.append(item)
    aggregate = aggregate_facts(profiles) if profiles else node_facts({})
    global_regimes, aggregate_candidates = match_rules(aggregate)
    for candidate in aggregate_candidates:
        item = dict(candidate)
        item["scope"] = "global"
        global_hypotheses.append(item)
    global_hypotheses.sort(key=lambda item: (-item["score"],
                                             item["rule"], item["scope"]))
    candidate_ids = sorted(rule["id"] for rule in RULES
                           if rule["kind"] == "candidate")
    rule_dispositions = {
        rule_id: RULE_DISPOSITIONS.get(rule_id, {
            "status": "open",
            "decision": "Unclassified candidate rule.",
            "evidence": "No terminal disposition recorded.",
        })
        for rule_id in candidate_ids
    }
    matched_rules = sorted({item["rule"] for item in global_hypotheses})
    open_rules = [rule_id for rule_id in matched_rules
                  if rule_dispositions[rule_id]["status"]
                  not in TERMINAL_DISPOSITIONS]
    registry_complete = all(rule_id in RULE_DISPOSITIONS
                            for rule_id in candidate_ids)
    terminal = registry_complete and not open_rules
    return {
        "tool": TOOL,
        "schema_version": SCHEMA_VERSION,
        "source_identity": suite.get("source_identity",
                                     repository_identity(ROOT)),
        "rule_catalog": catalog(),
        "admission_gates": ADMISSION_GATES,
        "facts": aggregate,
        "global_regimes": global_regimes,
        "scenarios": scenarios,
        "regime_matches": sorted({regime for scenario in scenarios
                                  for regime in scenario["regimes"]}),
        "candidate_hypotheses": global_hypotheses,
        "rule_dispositions": rule_dispositions,
        "closure": {
            "terminal": terminal,
            "registry_complete": registry_complete,
            "matched_rules": matched_rules,
            "open_rules": open_rules,
        },
        "next_action": ("hold_or_extend_measurement" if terminal
                        else "measure_candidate"),
    }


def load_receipts(directory: Path | None) -> dict:
    if not directory or not directory.exists():
        return {}
    receipts = {}
    for path in sorted(directory.glob("compare-rel-*-sf*.json")):
        stem = path.stem.split("-")
        if len(stem) < 4:
            continue
        key = f"{stem[2]}/{stem[3]}"
        try:
            receipts[key] = json.loads(path.read_text())
        except (OSError, json.JSONDecodeError):
            continue
    return receipts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile-suite", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--receipts", type=Path)
    args = parser.parse_args()
    suite = json.loads(args.profile_suite.read_text())
    plan = build_plan(suite, load_receipts(args.receipts))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(plan, indent=2, sort_keys=True) + "\n")
    print(json.dumps({
        "scenarios": len(plan["scenarios"]),
        "regimes": plan["regime_matches"],
        "candidates": [item["rule"] for item in plan["candidate_hypotheses"]],
        "next_action": plan["next_action"],
    }, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
