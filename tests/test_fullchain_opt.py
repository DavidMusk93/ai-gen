"""The full-chain optimization framework matches generic facts and gates promotion."""
import json
import pathlib
import stat
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import fullchain_opt
import fullchain_profile


def profile(nodes, compile_ns=0, execute_ns=100, sink_ns=0):
    return {
        "compile_ns": compile_ns,
        "execute_ns": execute_ns,
        "sink_ns": sink_ns,
        "profile_execute_ns": execute_ns,
        "node_count": len(nodes),
        "nodes": nodes,
    }


def node(kind, elapsed_ns, **extra):
    value = {
        "index": 0, "kind": kind, "input_rows": 0, "output_rows": 0,
        "build_rows": 0, "probe_rows": 0, "buckets": 0,
        "elapsed_ns": elapsed_ns, "limit": 0, "mode": 0,
        "selected_output": 0,
    }
    value.update(extra)
    return value


class FullchainOptFramework(unittest.TestCase):
    def test_facts_and_rules_ignore_query_identity(self):
        value = profile([
            node(0, 600, output_rows=12_000_000),
            node(1, 200, input_rows=12_000_000, output_rows=1_000_000,
                 selected_output=1),
        ], compile_ns=100, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertAlmostEqual(facts["scan_share"], 0.75)
        self.assertTrue(facts["selected_output_present"])
        regimes, candidates = fullchain_opt.match_rules(
            dict(facts, query="q1", scale="sf1"))
        self.assertIn("shared_selection_filter", regimes)
        self.assertEqual(candidates[0]["rule"], "source_tiled_scan_filter_fusion")
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_string_kernel_and_search_index_regimes(self):
        value = profile([
            node(0, 150, output_rows=3_000_000),
            node(1, 250, input_rows=3_000_000, output_rows=2_967_659,
                 mode=4, selected_output=1),
        ], compile_ns=100, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["string_kernel_nodes"], 1)
        self.assertEqual(facts["string_kernel_rows"], 3_000_000)
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("string_like_kernel_routed", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("filter_string_like_kernel", names)

    def test_string_short_circuit_regime(self):
        value = profile([
            node(1, 500, input_rows=12_000_000, output_rows=400_000,
                 mode=2, selected_output=1,
                 string_short_circuit=1),
        ], compile_ns=100, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["string_short_circuit_nodes"], 1)
        self.assertEqual(facts["string_short_circuit_rows"], 12_000_000)
        self.assertTrue(facts["string_short_circuit_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("filter_string_short_circuit_routed", regimes)
        self.assertNotIn("filter_string_like_kernel",
                         [c["rule"] for c in candidates])

    def test_filter_host_range_regime(self):
        value = profile([
            node(1, 120, input_rows=12_000_000, output_rows=150_000,
                 mode=2, fused=1, filter_host_range=1),
        ], execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["filter_host_range_nodes"], 1)
        self.assertEqual(facts["filter_host_range_rows"], 12_000_000)
        self.assertTrue(facts["filter_host_range_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("filter_host_range_routed", regimes)

    def test_filter_host_compare_simd_regime(self):
        value = profile([
            node(1, 40, input_rows=12_000_000, output_rows=7_500_000,
                 mode=3, fused=1, filter_host_compare_simd=1),
        ], execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["filter_host_compare_simd_nodes"], 1)
        self.assertEqual(facts["filter_host_compare_simd_rows"], 12_000_000)
        self.assertTrue(facts["filter_host_compare_simd_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("filter_host_compare_simd_routed", regimes)

    def test_dense_domain_join_regime(self):
        value = profile([
            node(3, 120, input_rows=59_000, build_rows=1_600_000,
                 probe_rows=59_000, buckets=400_000, join_domain=1),
        ], compile_ns=100, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["join_domain_nodes"], 1)
        self.assertEqual(facts["join_domain_rows"], 59_000)
        self.assertTrue(facts["join_domain_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("join_dense_domain_probed", regimes)

    def test_dense_group_domain_regime_clears_group_candidate(self):
        before = profile([
            node(4, 240, input_rows=12_000_000, output_rows=400_000,
                 mode=0, buckets=1_048_576),
        ], execute_ns=1000)
        before_facts = fullchain_opt.node_facts(before)
        _, before_candidates = fullchain_opt.match_rules(before_facts)
        self.assertIn("group_compact_state_layout",
                      [item["rule"] for item in before_candidates])
        after = profile([
            node(4, 60, input_rows=12_000_000, output_rows=400_000,
                 mode=0, buckets=400_000, group_domain=1),
        ], execute_ns=1000)
        facts = fullchain_opt.node_facts(after)
        self.assertEqual(facts["group_domain_nodes"], 1)
        self.assertEqual(facts["group_domain_rows"], 12_000_000)
        self.assertTrue(facts["group_domain_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("group_dense_domain_routed", regimes)
        self.assertNotIn("group_compact_state_layout",
                         [item["rule"] for item in candidates])
        host_profile = profile([
            node(4, 200, input_rows=236_958, output_rows=236_900,
                 mode=0, buckets=524_288, group_host=1),
        ], execute_ns=1000)
        host_facts = fullchain_opt.node_facts(host_profile)
        self.assertEqual(host_facts["group_host_nodes"], 1)
        self.assertEqual(host_facts["group_host_rows"], 236_958)
        self.assertTrue(host_facts["group_host_present"])
        host_regimes, host_candidates = fullchain_opt.match_rules(host_facts)
        self.assertIn("group_host_kernel_routed", host_regimes)
        self.assertNotIn("group_compact_state_layout",
                         [item["rule"] for item in host_candidates])

    def test_fused_scan_filter_is_regime_and_advances_candidate(self):
        value = profile([
            node(0, 600, output_rows=12_000_000, mode=1),
            node(1, 200, input_rows=12_000_000, output_rows=1_000_000,
                 mode=2, selected_output=1),
        ], compile_ns=100, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["fused_scan_rows"], 12_000_000)
        self.assertEqual(facts["fused_filter_rows"], 12_000_000)
        self.assertEqual(facts["fused_filter_output_rows"], 1_000_000)
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_filter_fused", regimes)
        self.assertIn("shared_selection_filter", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("source_tiled_scan_filter_fusion", names)
        self.assertIn("scan_tiled_operator_fusion", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_tiled_operator_fusion_is_regime_and_clears_candidates(self):
        value = profile([
            node(0, 600, output_rows=12_000_000, mode=2, fused=1),
            node(1, 30, input_rows=12_000_000, output_rows=3_000_000,
                 mode=3, fused=1),
            node(4, 50, input_rows=3_000_000, output_rows=100,
                 mode=0, fused=1),
        ], compile_ns=100, execute_ns=800)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["tiled_stream_scan_rows"], 12_000_000)
        self.assertEqual(facts["stream_filter_rows"], 12_000_000)
        self.assertEqual(facts["fused_operator_rows"], 3_000_000)
        self.assertTrue(facts["tiled_operator_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_tiled_operator_fused", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("scan_tiled_operator_fusion", names)
        self.assertNotIn("source_tiled_scan_filter_fusion", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_lazy_payload_decode_is_regime_and_clears_candidate(self):
        base = [
            node(0, 600, output_rows=12_000_000, mode=1, fused=1),
            node(1, 200, input_rows=12_000_000, output_rows=150_000,
                 mode=2, selected_output=1, fused=1),
        ]
        before = fullchain_opt.node_facts(profile(base, execute_ns=1000))
        _, candidates = fullchain_opt.match_rules(before)
        names = [item["rule"] for item in candidates]
        self.assertIn("scan_payload_late_materialization", names)
        after_nodes = [
            node(0, 500, output_rows=12_000_000, mode=1, fused=1, lazy=1,
                 lazy_columns=3, lazy_rows=11_970_000),
            node(1, 200, input_rows=12_000_000, output_rows=150_000,
                 mode=2, selected_output=1, fused=1),
        ]
        facts = fullchain_opt.node_facts(profile(after_nodes, execute_ns=1000))
        self.assertEqual(facts["lazy_scan_rows"], 11_970_000)
        self.assertEqual(facts["max_lazy_columns"], 3)
        self.assertTrue(facts["lazy_payload_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_lazy_payload_fused", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("scan_payload_late_materialization", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_compact_lazy_offsets_regime(self):
        value = profile([
            node(0, 500, output_rows=12_000_000, mode=1, fused=1, lazy=1,
                 lazy_columns=3, lazy_rows=11_970_000, lazy_compact=1),
        ], execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["lazy_compact_nodes"], 1)
        self.assertEqual(facts["lazy_compact_rows"], 11_970_000)
        self.assertTrue(facts["lazy_compact_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("scan_lazy_payload_fused", regimes)
        self.assertIn("scan_lazy_compact_offsets", regimes)

    def test_join_host_probe_regime(self):
        value = profile([
            node(3, 900, input_rows=12_000_000, output_rows=12_000,
                 build_rows=396, probe_rows=12_000_000,
                 join_host_probe=1),
        ], compile_ns=10, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["join_host_probe_nodes"], 1)
        self.assertEqual(facts["join_host_probe_rows"], 12_000_000)
        self.assertTrue(facts["join_host_probe_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("join_host_probe_routed", regimes)

    def test_join_sorted_merge_regime(self):
        value = profile([
            node(3, 900, input_rows=12_000_000, output_rows=1_800_000,
                 build_rows=455_620, probe_rows=12_000_000,
                 join_sorted_merge=1),
        ], compile_ns=10, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["join_sorted_merge_nodes"], 1)
        self.assertEqual(facts["join_sorted_merge_rows"], 12_000_000)
        self.assertTrue(facts["join_sorted_merge_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("join_sorted_merge_routed", regimes)

    def test_runtime_join_filter_regime(self):
        value = profile([
            node(0, 600, input_rows=0, output_rows=6_000_000,
                 scan_runtime_filter=1),
        ], compile_ns=10, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["runtime_filter_nodes"], 1)
        self.assertEqual(facts["runtime_filter_rows"], 6_000_000)
        self.assertTrue(facts["runtime_filter_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("runtime_join_filter_routed", regimes)

    def test_join_probe_prefilter_regime(self):
        value = profile([
            node(3, 900, input_rows=2_570_970, output_rows=404_288,
                 build_rows=461_737, probe_rows=675_568,
                 join_prefilter=1, join_prefilter_saved_rows=2_109_233),
        ], compile_ns=10, execute_ns=1000)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["join_prefilter_nodes"], 1)
        self.assertEqual(facts["join_prefilter_saved_rows"], 2_109_233)
        self.assertTrue(facts["join_prefilter_present"])
        regimes, _ = fullchain_opt.match_rules(facts)
        self.assertIn("join_probe_prefilter_routed", regimes)

    def test_raw_predicate_pushdown_is_regime_and_clears_candidates(self):
        def base_profile(raw_eligible=1, raw_columns=2):
            return profile([
                node(0, 600, output_rows=12_000_000, mode=1, fused=1,
                     raw_eligible=raw_eligible, raw_columns=raw_columns),
                node(1, 200, input_rows=12_000_000, output_rows=150_000,
                     mode=2, selected_output=1, fused=1),
            ], execute_ns=1000)
        before = fullchain_opt.node_facts(base_profile())
        self.assertEqual(before["raw_eligible_nodes"], 1)
        self.assertEqual(before["raw_eligible_rows"], 12_000_000)
        self.assertEqual(before["raw_eligible_multi_column_nodes"], 1)
        self.assertEqual(before["raw_columns_max"], 2)
        self.assertFalse(before["raw_predicate_present"])
        _, candidates = fullchain_opt.match_rules(before)
        names = [item["rule"] for item in candidates]
        self.assertIn("scan_raw_predicate_pushdown", names)
        self.assertIn("scan_payload_late_materialization", names)
        _, ineligible = fullchain_opt.match_rules(
            fullchain_opt.node_facts(base_profile(raw_eligible=0,
                                                  raw_columns=0)))
        self.assertNotIn("scan_raw_predicate_pushdown",
                         [item["rule"] for item in ineligible])
        _, single_column = fullchain_opt.match_rules(
            fullchain_opt.node_facts(base_profile(raw_columns=1)))
        self.assertNotIn("scan_raw_predicate_pushdown",
                         [item["rule"] for item in single_column])
        after = profile([
            node(0, 450, output_rows=12_000_000, mode=1, fused=1,
                 raw_predicate=1, raw_rows=11_995_948,
                 raw_candidates=227_633),
            node(1, 50, input_rows=12_000_000, output_rows=150_000,
                 mode=2, selected_output=1, fused=1),
        ], execute_ns=800)
        facts = fullchain_opt.node_facts(after)
        self.assertEqual(facts["raw_predicate_rows"], 11_995_948)
        self.assertEqual(facts["raw_candidate_rows"], 227_633)
        self.assertTrue(facts["raw_predicate_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_raw_predicate_fused", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("scan_raw_predicate_pushdown", names)
        self.assertNotIn("scan_payload_late_materialization", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_multi_consumer_fanout_is_regime_and_clears_candidate(self):
        base = profile([
            node(0, 700, output_rows=12_000_000, mode=0, consumers=2),
            node(7, 80, input_rows=12_000_000, output_rows=7_500_000),
            node(10, 90, input_rows=12_000_000, output_rows=3_000_000),
        ], execute_ns=900)
        before = fullchain_opt.node_facts(base)
        self.assertEqual(before["multi_consumer_scan_rows"], 12_000_000)
        self.assertEqual(before["fanout_scan_rows"], 0)
        _, candidates = fullchain_opt.match_rules(before)
        names = [item["rule"] for item in candidates]
        self.assertIn("scan_multi_consumer_fusion", names)
        after = profile([
            node(0, 500, output_rows=12_000_000, mode=3, fused=1,
                 consumers=2, branches=2, skipped_columns=1),
            node(7, 80, input_rows=12_000_000, output_rows=7_500_000,
                 mode=3, fused=1),
            node(10, 90, input_rows=12_000_000, output_rows=3_000_000,
                 mode=0, fused=1),
        ], execute_ns=700)
        facts = fullchain_opt.node_facts(after)
        self.assertEqual(facts["fanout_scan_rows"], 12_000_000)
        self.assertEqual(facts["max_fanout_branches"], 2)
        self.assertTrue(facts["fanout_present"])
        self.assertEqual(facts["skipped_column_slots"], 1)
        self.assertEqual(facts["dead_column_scan_rows"], 12_000_000)
        self.assertTrue(facts["dead_column_pruned_present"])
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_fanout_fused", regimes)
        self.assertIn("scan_dead_column_pruned", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("scan_multi_consumer_fusion", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_swapped_semi_join_stream_is_regime_and_counts_join_facts(self):
        value = profile([
            node(0, 500, output_rows=12_000_000, mode=2, fused=1),
            node(1, 75, input_rows=12_000_000, output_rows=7_500_000,
                 mode=3, fused=1),
            node(3, 75, input_rows=7_500_000, build_rows=115_000,
                 probe_rows=7_500_000, output_rows=105_000, mode=2, fused=1),
        ], execute_ns=650)
        facts = fullchain_opt.node_facts(value)
        self.assertEqual(facts["join_swap_probe_rows"], 7_500_000)
        self.assertTrue(facts["join_swap_present"])
        self.assertAlmostEqual(facts["join_share"], 75 / 650)
        self.assertAlmostEqual(facts["group_share"], 0.0)
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("scan_join_build_swapped", regimes)
        self.assertIn("scan_tiled_operator_fused", regimes)
        names = [item["rule"] for item in candidates]
        self.assertNotIn("scan_tiled_operator_fusion", names)
        self.assertNotIn("join_build_probe_layout", names)
        self.assertIn("small_build_domain_probe", names)
        _, renamed = fullchain_opt.match_rules(
            dict(facts, query="q99", scale="sf2"))
        self.assertEqual(candidates, renamed)

    def test_sorted_group_and_heap_are_regimes_not_candidates(self):
        value = profile([
            node(4, 500, input_rows=12_000_000, output_rows=3_000_000,
                 mode=1),
            node(5, 100, input_rows=800, output_rows=20, limit=20, mode=1),
        ], execute_ns=800)
        facts = fullchain_opt.node_facts(value)
        regimes, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("sorted_group_sequential", regimes)
        self.assertIn("bounded_topk_heap_admitted", regimes)
        self.assertFalse(any(item["rule"] == "topn_bounded_heap"
                             for item in candidates))

    def test_full_small_limit_topn_creates_candidate(self):
        value = profile([
            node(5, 100, input_rows=50_000, output_rows=20, limit=20, mode=0),
        ], execute_ns=100)
        facts = fullchain_opt.node_facts(value)
        _, candidates = fullchain_opt.match_rules(facts)
        self.assertIn("topn_bounded_heap",
                      [item["rule"] for item in candidates])

    def test_plan_is_deterministic_and_gated(self):
        suite = {
            "source_identity": {"repo_digest": "digest"},
            "cases": [
                {"query": "q1", "scale": "sf2", "profile": profile([
                    node(0, 700, output_rows=12_000_000),
                    node(1, 100, input_rows=12_000_000, output_rows=100,
                         selected_output=1),
                ], compile_ns=100, execute_ns=900)},
                {"query": "q17", "scale": "sf2", "profile": profile([
                    node(3, 100, input_rows=12_000_000, build_rows=396,
                         probe_rows=12_000_000, buckets=1024),
                    node(4, 300, input_rows=12_000_000, output_rows=400_000,
                         mode=0, buckets=2097152),
                ], execute_ns=500)},
            ],
        }
        first = fullchain_opt.build_plan(suite)
        second = fullchain_opt.build_plan(suite)
        self.assertEqual(first, second)
        self.assertFalse(first["admission_gates"]["query_names_in_rules"])
        self.assertTrue(first["admission_gates"]["exact_oracle_required"])
        self.assertEqual(first["next_action"],
                         "hold_or_extend_measurement")
        self.assertTrue(first["closure"]["terminal"])
        self.assertTrue(first["closure"]["registry_complete"])
        self.assertEqual(first["closure"]["open_rules"], [])
        self.assertIn("small_build_domain_probe",
                      first["closure"]["matched_rules"])
        self.assertEqual(first["source_identity"]["repo_digest"], "digest")
        rules = [item["rule"] for item in first["candidate_hypotheses"]]
        self.assertIn("source_tiled_scan_filter_fusion", rules)
        self.assertIn("group_compact_state_layout", rules)
        self.assertIn("small_build_domain_probe", rules)
        self.assertTrue(all(item["disposition"] != "open"
                            for item in first["candidate_hypotheses"]))
        self.assertTrue(all("query" not in item for item in
                            fullchain_opt.catalog()))

    def test_every_candidate_rule_has_terminal_disposition(self):
        candidate_ids = {rule["id"] for rule in fullchain_opt.RULES
                         if rule["kind"] == "candidate"}
        self.assertEqual(candidate_ids,
                         set(fullchain_opt.RULE_DISPOSITIONS))
        for rule_id in candidate_ids:
            self.assertIn(
                fullchain_opt.RULE_DISPOSITIONS[rule_id]["status"],
                fullchain_opt.TERMINAL_DISPOSITIONS)

    def test_profile_pipeline_and_cli(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            bench = root / "fake_bench.py"
            bench.write_text(
                "#!/usr/bin/env python3\n"
                "import json, os, sys\n"
                "out = os.environ['AIGEN_REL_PROFILE_OUT']\n"
                "profile = {'compile_ns': 0, 'execute_ns': 10, 'sink_ns': 1,"
                " 'profile_execute_ns': 9, 'node_count': 1, 'nodes':"
                " [{'index': 0, 'kind': 4, 'input_rows': 100, 'output_rows': 2,"
                " 'build_rows': 0, 'probe_rows': 0, 'buckets': 0,"
                " 'elapsed_ns': 9, 'limit': 0, 'mode': 1,"
                " 'selected_output': 0}]}\n"
                "open(out, 'w').write(json.dumps(profile))\n"
                "print(json.dumps({'query': sys.argv[2], 'elapsed_ns': 16}))\n")
            bench.chmod(bench.stat().st_mode | stat.S_IXUSR)
            cases = root / "cases.json"
            cases.write_text(json.dumps({"cases": [
                {"query": "Q1", "scale": "SF2", "raw_dir": "/tmp/raw/q1"}]}))
            out_dir = root / "profile-out"
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts/fullchain_profile.py"),
                 "--cases", str(cases), "--out", str(out_dir),
                 "--bench", str(bench)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            suite = json.loads((out_dir / "profile-suite.json").read_text())
            self.assertEqual(suite["case_count"], 1)
            self.assertEqual(suite["cases"][0]["query"], "q1")
            self.assertNotIn("raw_dir", suite["cases"][0])
            plan_out = root / "plan.json"
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts/fullchain_opt.py"),
                 "--profile-suite", str(out_dir / "profile-suite.json"),
                 "--out", str(plan_out)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = json.loads(plan_out.read_text())
            self.assertIn("sorted_group_sequential", plan["regime_matches"])
            self.assertEqual(plan["next_action"],
                             "hold_or_extend_measurement")

    def test_duplicate_profile_cases_are_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "cases.json"
            path.write_text(json.dumps({"cases": [
                {"query": "q1", "scale": "sf1", "raw_dir": "/a"},
                {"query": "Q1", "scale": "SF1", "raw_dir": "/b"},
            ]}))
            with self.assertRaises(ValueError):
                fullchain_profile.load_cases(path)


if __name__ == "__main__":
    unittest.main()
