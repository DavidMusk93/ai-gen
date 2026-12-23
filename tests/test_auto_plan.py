"""A late-stage measured improvement must use the predeclared decision margin."""
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "auto_plan.py"
sys.path.insert(0, str(SCRIPT.parent))
from source_identity import repository_identity


class MarginContract(unittest.TestCase):
    def plan(self, margin=None, override=None, grid=False, verified=None,
             quiet=True, growth=0):
        with tempfile.TemporaryDirectory() as directory:
            receipt = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            value = {"rows": 100, "candidates": [
                {"plan": "q3", "strategy": name, "opt_level": 3,
                 "prepared": True, "eligible": True, "median_ns": time,
                 "relative_mad": 0.001, "compile_cpu_ns": compile_time}
                for name, time, compile_time in (("candidate", 1000, 20),
                                                  ("control", 1015, 10))]}
            if margin is not None:
                value["protocol"] = {"margin_percent": margin}
            if grid:
                value["tool"] = "aigen_q6_grid" if grid == "q6" else "aigen_join_grid"
                if grid == "q6":
                    value["host_quiet"] = {"verified": quiet}
                for candidate in value["candidates"]:
                    candidate["exact"] = True
                    candidate["destroy_mapping_growth"] = growth
                    if verified is not None:
                        candidate["timed_protocol_verified"] = verified
            receipt.write_text(json.dumps(value))
            command = [sys.executable, str(SCRIPT), "--receipt", str(receipt),
                       "--out", str(output)]
            if override is not None:
                command += ["--margin", str(override)]
            result = subprocess.run(command, capture_output=True, text=True)
            return result, json.loads(output.read_text()) if output.exists() else None

    def test_one_percent_predeclared_gain_is_resolved(self):
        result, plan = self.plan(1.0)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["per_plan"][0]["resolved"])
        self.assertEqual(plan["protocol"]["margin_percent"], 1.0)
        self.assertEqual(plan["carried_forward"], ["q3/candidate/O3"])

    def test_legacy_receipt_and_override_keep_three_percent(self):
        for margin, override in ((None, None), (1.0, 3.0)):
            result, plan = self.plan(margin, override)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse(plan["per_plan"][0]["resolved"])
            self.assertEqual(plan["protocol"]["margin_percent"], 3.0)

    def test_invalid_margin_is_refused(self):
        for margin in (0, -1, 101, "one", float("nan"), True):
            result, plan = self.plan(margin)
            self.assertNotEqual(result.returncode, 0)
            self.assertIsNone(plan)

    def test_unverified_join_timing_is_refused(self):
        for verified in (None, False):
            result, plan = self.plan(1, grid=True, verified=verified)
            self.assertNotEqual(result.returncode, 0)
            self.assertIsNone(plan)
            self.assertIn("verified timed protocol", result.stderr)
        result, plan = self.plan(1, grid=True, verified=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["per_plan"][0]["resolved"])

    def test_q6_requires_quiet_host_exact_timing_and_teardown(self):
        for quiet, growth, verified in ((False, 0, True), (True, 1, True),
                                        (True, 0, False)):
            result, plan = self.plan(1, grid="q6", verified=verified, quiet=quiet, growth=growth)
            self.assertNotEqual(result.returncode, 0)
            self.assertIsNone(plan)
        result, plan = self.plan(1, grid="q6", verified=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["per_plan"][0]["resolved"])
        self.assertIn("scripts/bench_q6.py", plan["next"]["command"])
        self.assertFalse(plan["gaps"])

    def test_flow_grid_carries_packed_and_preserves_strategy_list(self):
        with tempfile.TemporaryDirectory() as directory:
            receipt = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            candidates = []
            for name, time_ns in (("direct", 1000), ("packed", 900)):
                candidates.append({
                    "plan": "q1_flow", "strategy": name, "opt_level": 3,
                    "prepared": True, "eligible": True, "exact": True,
                    "timed_protocol_verified": True, "destroy_mapping_growth": 0,
                    "median_ns": time_ns, "relative_mad": 0.001,
                    "compile_cpu_ns": 10, "object_bytes": 100})
            receipt.write_text(json.dumps({
                "tool": "aigen_flow_grid", "rows": 100, "host_quiet": {"verified": True},
                "protocol": {"margin_percent": 1, "order": "alternating paired",
                             "live_lanes": 1, "strategies": ["direct", "packed"]},
                "candidates": candidates}))
            result = subprocess.run([sys.executable, str(SCRIPT), "--receipt", str(receipt),
                                     "--out", str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = json.loads(output.read_text())
            self.assertEqual(plan["carried_forward"], ["q1_flow/packed/O3"])
            self.assertIn("--strategies direct,packed", plan["next"]["command"])

    def test_parquet_write_grid_carries_writer_and_next_command(self):
        with tempfile.TemporaryDirectory() as directory:
            receipt = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            candidates = []
            for name, time_ns, byte_size in (("plain_snappy", 900, 150),
                                             ("adaptive_snappy", 700, 100),
                                             ("adaptive_raw", 600, 130)):
                candidates.append({
                    "plan": "q6_parquet_write", "strategy": name, "opt_level": 3,
                    "prepared": True, "eligible": True, "exact": True,
                    "timed_protocol_verified": True, "destroy_mapping_growth": 0,
                    "median_ns": time_ns, "relative_mad": 0.001,
                    "compile_cpu_ns": 0, "object_bytes": 0,
                    "bytes": byte_size})
            receipt.write_text(json.dumps({
                "tool": "aigen_parquet_write_grid", "rows": {},
                "host_quiet": {"verified": True},
                "protocol": {"margin_percent": 1, "order": "alternating paired",
                             "live_lanes": 1, "core": 47, "byte_budget_percent": 5,
                             "strategies": ["plain_snappy", "adaptive_snappy",
                                            "adaptive_raw"]},
                "candidates": candidates}))
            result = subprocess.run([sys.executable, str(SCRIPT), "--receipt", str(receipt),
                                     "--out", str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = json.loads(output.read_text())
            self.assertEqual(plan["carried_forward"], ["q6_parquet_write/adaptive_snappy/O3"])
            self.assertEqual(plan["byte_policy"]["minimum_bytes"], 100)
            self.assertEqual(plan["byte_policy"]["rejected"],
                             ["q6_parquet_write/plain_snappy/O3",
                              "q6_parquet_write/adaptive_raw/O3"])
            self.assertIn("bench_parquet_write.py", plan["next"]["command"])
            self.assertIn("--strategies plain_snappy,adaptive_snappy,adaptive_raw",
                          plan["next"]["command"])
            self.assertFalse(plan["gaps"])

    def test_flow_alloc_grid_decides_each_metric_and_preserves_allocators(self):
        with tempfile.TemporaryDirectory() as directory:
            receipt = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            candidates = []
            for metric, winner in (("load", "buddy"), ("query", "staging_huge")):
                for allocator, time_ns in (("fread64", 1200), ("buddy", 1100),
                                           ("staging_huge", 1050)):
                    candidates.append({
                        "plan": f"q1_flow_{metric}", "strategy": allocator,
                        "allocator": allocator, "opt_level": 3,
                        "prepared": True, "eligible": True, "exact": True,
                        "timed_protocol_verified": True, "destroy_mapping_growth": 0,
                        "median_ns": time_ns if allocator == winner else 1300,
                        "relative_mad": 0.001, "compile_cpu_ns": 10,
                        "object_bytes": 100})
            receipt.write_text(json.dumps({
                "tool": "aigen_flow_alloc_grid", "rows": 100,
                "host_quiet": {"verified": True},
                "protocol": {"margin_percent": 1, "order": "alternating paired",
                             "live_lanes": 1, "variable": "input allocator",
                             "query": "q1", "strategy": "vector",
                             "allocators": ["fread64", "buddy", "staging_huge"]},
                "candidates": candidates}))
            result = subprocess.run([sys.executable, str(SCRIPT), "--receipt", str(receipt),
                                     "--out", str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = json.loads(output.read_text())
            self.assertEqual(plan["carried_forward"],
                             ["q1_flow_load/buddy/O3", "q1_flow_query/staging_huge/O3"])
            self.assertIn("bench_flow_alloc.py", plan["next"]["command"])
            self.assertIn("--allocators fread64,buddy,staging_huge",
                          plan["next"]["command"])

    def test_flow_alloc_grid_unquiet_stays_unresolved(self):
        with tempfile.TemporaryDirectory() as directory:
            receipt = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            receipt.write_text(json.dumps({
                "tool": "aigen_flow_alloc_grid", "host_quiet": {"verified": False},
                "protocol": {"margin_percent": 1, "order": "alternating paired",
                             "live_lanes": 1, "variable": "input allocator",
                             "allocators": ["fread64", "buddy"]},
                "candidates": [{"exact": True, "timed_protocol_verified": True,
                                "destroy_mapping_growth": 0}]}))
            subprocess.run([sys.executable, str(SCRIPT), "--receipt", str(receipt),
                            "--out", str(output)], check=True, capture_output=True)
            plan = json.loads(output.read_text())
            self.assertEqual(plan["carried_forward"], [])
            self.assertEqual(plan["unresolved"][0]["reason"], "host was not quiet")


    def test_grid_hardware_model_normalizes_auto_bench_counters(self):
        receipt = {
            "tool": "aigen_autobench",
            "rows": 100,
            "workload_profile": {"rows": 100, "columns": 3, "column_bytes": 1200},
            "protocol": {"margin_percent": 1.0},
            "candidates": [
                {"plan": "q1", "strategy": "fast", "opt_level": 3,
                 "prepared": True, "exact": True, "eligible": True,
                 "median_ns": 2000, "relative_mad": 0.001,
                 "hardware": {"status": "ok", "cycles": 6000,
                              "instructions": 9000, "branch_misses": 30,
                              "cache_misses": 20}},
                {"plan": "q1", "strategy": "slow", "opt_level": 3,
                 "prepared": True, "exact": True, "eligible": True,
                 "median_ns": 4000, "relative_mad": 0.001,
                 "hardware": {"status": "ok", "cycles": 12000,
                              "instructions": 18000, "branch_misses": 60,
                              "cache_misses": 40}},
            ],
        }
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "receipt.json"
            output = pathlib.Path(directory) / "plan.json"
            path.write_text(json.dumps(receipt))
            result = subprocess.run(
                [sys.executable, str(SCRIPT), "--receipt", str(path),
                 "--out", str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = json.loads(output.read_text())
        model = plan["hardware_models"][0]
        self.assertEqual(model["plan"], "q1")
        self.assertEqual(model["cycles_per_row"], 60.0)
        self.assertEqual(model["instructions_per_row"], 90.0)
        self.assertAlmostEqual(model["ipc"], 1.5)
        self.assertAlmostEqual(model["ns_per_row"], 20.0)
        self.assertTrue(model["runner_up"]["hardware_supports_timing"])


class SuiteContract(unittest.TestCase):
    def receipt(self, tool, query, ratio, **overrides):
        host = {"model": "Test CPU", "logical_cpus": 8, "kernel": "test",
                "affinity": [16], "smt_siblings": [16, 80], "hostname": "benchmark-host"}
        value = {
            "schema": 1, "tool": tool, "query": query,
            "host": host,
            "host_quiet": {"verified": True},
            "source_identity": {"repo_digest": repository_identity()["repo_digest"]},
            "lane_sha256": "lane-test",
            "eligible": True,
            "median_ns": {"aigen": ratio * 1000, "duckdb": 1000},
            "aigen_over_duckdb": ratio,
            "protocol": {"order": "alternating paired", "threads": 1,
                         "live_lanes": 1, "rounds": 11},
            "engine_config": {"aigen_workers": 1, "duckdb_threads": 1},
            "mismatches": [],
        }
        if tool == "compare_flow_q1":
            value["exact_integer_sums_counts"] = True
        elif tool == "compare_flow_q6":
            value["exact_integer_sum_count"] = True
        elif tool == "compare_q6" or tool == "compare_parquet_q6":
            value["exact"] = True
        elif tool == "compare_q3":
            value["answer_checked_against_duckdb"] = True
            value["measurement_status"] = "qualified"
        elif tool in ("compare_q4", "compare_q5", "compare_q7", "compare_q8",
                      "compare_q10", "compare_q11", "compare_q12", "compare_q13",
                      "compare_q14", "compare_q15", "compare_q17", "compare_q18",
                      "compare_q19", "compare_q22", "compare_q9", "compare_q16",
                      "compare_q20", "compare_q21", "compare_q2"):
            value["answer_checked_against_duckdb"] = True
            value["measurement_status"] = "qualified"
        value.update(overrides)
        return value

    def run_suite(self, receipts, scenarios=None):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            entries = []
            for name, value in receipts.items():
                path = root / f"{name}.json"
                path.write_text(json.dumps(value))
                entries.append({"id": name, "query": value["query"],
                                "scale": "sf1" if name.endswith("1") else "sf2",
                                "complexity": "complex",
                                "tpch_complete": value["query"] in {"q1", "q6"},
                                "compare": path.name})
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps({
                "schema": 1, "name": "synthetic-tpch-suite",
                "requirements": {"min_distinct_queries": 3, "min_scenarios": 6,
                                 "min_scales": 2},
                "limitations": ["encoded inputs exclude parsing"],
                "scenarios": scenarios if scenarios is not None else entries,
            }))
            output = root / "suite-plan.json"
            result = subprocess.run([sys.executable, str(SCRIPT), "--suite",
                                     str(manifest), "--out", str(output)],
                                    capture_output=True, text=True)
            return result, json.loads(output.read_text()) if output.exists() else None

    def base_receipts(self):
        return {
            "q1-sf1": self.receipt("compare_flow_q1", "q1", 0.05),
            "q1-sf2": self.receipt("compare_flow_q1", "q1", 0.05),
            "q3-sf1": self.receipt("compare_q3", "q3", 0.40),
            "q3-sf2": self.receipt("compare_q3", "q3", 0.40),
            "q6-sf1": self.receipt("compare_flow_q6", "q6", 0.12),
            "q6-sf2": self.receipt("compare_flow_q6", "q6", 0.12),
        }

    def test_parquet_q6_receipt_is_accepted_and_bounded(self):
        receipts = self.base_receipts()
        receipts["pq6-sf1"] = self.receipt("compare_parquet_q6", "q6", 0.80)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        row = next(item for item in plan["scenarios"] if item["id"] == "pq6-sf1")
        self.assertTrue(row["ok"])
        self.assertEqual(row["tool"], "compare_parquet_q6")
        self.assertEqual(plan["sota"]["claim"], "bounded-specialized-suite")
        self.assertFalse(plan["sota"]["general_sota"])

    def test_parquet_q6_multi_thread_receipt_is_rejected(self):
        receipts = self.base_receipts()
        receipts["pq6-sf2"] = self.receipt(
            "compare_parquet_q6", "q6", 0.80,
            protocol={"order": "alternating paired", "threads": 2,
                      "live_lanes": 1, "rounds": 11})
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(any(item["scenario"] == "pq6-sf2" for item in plan["unresolved"]))

    def test_suite_reports_bounded_coverage_not_general_sota(self):
        result, plan = self.run_suite(self.base_receipts())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["claim"] if "claim" in plan else plan["sota"]["claim"],
                         "bounded-specialized-suite")
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertFalse(plan["sota"]["general_sota"])
        self.assertEqual(plan["summary"]["distinct_queries"], ["q1", "q3", "q6"])
        self.assertEqual(plan["summary"]["complete_tpch_queries"], ["q1", "q6"])
        self.assertEqual(plan["summary"]["aigen_wins"], 6)
        self.assertAlmostEqual(plan["summary"]["geometric_mean_ratio"],
                               (0.05 ** 2 * 0.40 ** 2 * 0.12 ** 2) ** (1 / 6))
        self.assertTrue(any("22" in reason for reason in plan["sota"]["reasons"]))

    def test_suite_accepts_compare_q4_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q4-sf1"] = self.receipt("compare_q4", "q4", 0.25)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q3", "q4", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q4-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q4")

        receipts = self.base_receipts()
        receipts["q4-sf1"] = self.receipt(
            "compare_q4", "q4", 0.25, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q4 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q14_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q14-sf1"] = self.receipt("compare_q14", "q14", 0.55)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q14", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q14-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q14")

        receipts = self.base_receipts()
        receipts["q14-sf1"] = self.receipt(
            "compare_q14", "q14", 0.55, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q14 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q10_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q10-sf1"] = self.receipt("compare_q10", "q10", 0.30)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q10", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q10-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q10")

        receipts = self.base_receipts()
        receipts["q10-sf1"] = self.receipt(
            "compare_q10", "q10", 0.30, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q10 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q18_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q18-sf1"] = self.receipt("compare_q18", "q18", 0.20)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q18", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q18-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q18")

        receipts = self.base_receipts()
        receipts["q18-sf1"] = self.receipt(
            "compare_q18", "q18", 0.20, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q18 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q11_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q11-sf1"] = self.receipt("compare_q11", "q11", 0.10)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q11", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q11-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q11")

        receipts = self.base_receipts()
        receipts["q11-sf1"] = self.receipt(
            "compare_q11", "q11", 0.10, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q11 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q5_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q5-sf1"] = self.receipt("compare_q5", "q5", 0.12)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q3", "q5", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q5-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q5")

        receipts = self.base_receipts()
        receipts["q5-sf1"] = self.receipt(
            "compare_q5", "q5", 0.12, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q5 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q13_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q13-sf1"] = self.receipt("compare_q13", "q13", 0.03)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q13", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q13-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q13")

        receipts = self.base_receipts()
        receipts["q13-sf1"] = self.receipt(
            "compare_q13", "q13", 0.03, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q13 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q17_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q17-sf1"] = self.receipt("compare_q17", "q17", 0.06)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q17", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q17-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q17")

        receipts = self.base_receipts()
        receipts["q17-sf1"] = self.receipt(
            "compare_q17", "q17", 0.06, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q17 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q7_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q7-sf1"] = self.receipt("compare_q7", "q7", 0.10)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q3", "q6", "q7"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q7-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q7")

        receipts = self.base_receipts()
        receipts["q7-sf1"] = self.receipt(
            "compare_q7", "q7", 0.10, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q7 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q8_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q8-sf1"] = self.receipt("compare_q8", "q8", 0.10)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q3", "q6", "q8"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q8-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q8")

        receipts = self.base_receipts()
        receipts["q8-sf1"] = self.receipt(
            "compare_q8", "q8", 0.10, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q8 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q12_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q12-sf1"] = self.receipt("compare_q12", "q12", 0.40)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q12", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q12-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q12")

        receipts = self.base_receipts()
        receipts["q12-sf1"] = self.receipt(
            "compare_q12", "q12", 0.40, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q12 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q19_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q19-sf1"] = self.receipt("compare_q19", "q19", 0.20)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q19", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q19-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q19")

        receipts = self.base_receipts()
        receipts["q19-sf1"] = self.receipt(
            "compare_q19", "q19", 0.20, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q19 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_accepts_compare_q22_and_emits_extension_decision(self):
        receipts = self.base_receipts()
        receipts["q22-sf1"] = self.receipt("compare_q22", "q22", 0.20)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q22-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q22")
        self.assertEqual(plan["next_action"]["kind"], "extend_coverage")
        self.assertEqual(plan["next_action"]["query"], "q22")

        receipts = self.base_receipts()
        receipts["q22-sf1"] = self.receipt(
            "compare_q22", "q22", 0.20, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q22 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_next_action_accounts_for_q22_coverage(self):
        receipts = self.base_receipts()
        receipts["q22-sf1"] = self.receipt("compare_q22", "q22", 0.20)
        scenario = {
            "id": "q22-sf1", "query": "q22", "scale": "sf1",
            "complexity": "q22", "tpch_complete": True,
            "compare": "q22-sf1.json",
        }
        result, plan = self.run_suite(
            {key: value for key, value in receipts.items() if key == "q22-sf1"},
            scenarios=[scenario])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["next_action"]["kind"], "extend_coverage")
        self.assertEqual(plan["next_action"]["query"], "q9")
        self.assertIn("q2", plan["coverage_extension"]["uncovered_queries"])

    def test_suite_accepts_compare_q9_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q9-sf1"] = self.receipt("compare_q9", "q9", 0.30)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q9-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q9")

        receipts = self.base_receipts()
        receipts["q9-sf1"] = self.receipt(
            "compare_q9", "q9", 0.30, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q9 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_next_action_accounts_for_q9_and_q22_coverage(self):
        receipts = {"q22-sf1": self.receipt("compare_q22", "q22", 0.20),
                    "q9-sf1": self.receipt("compare_q9", "q9", 0.30)}
        scenarios = [
            {"id": key, "query": value["query"], "scale": "sf1",
             "complexity": value["query"], "tpch_complete": True,
             "compare": f"{key}.json"}
            for key, value in receipts.items()
        ]
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["next_action"]["query"], "q16")

    def test_suite_accepts_compare_q16_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q16-sf1"] = self.receipt("compare_q16", "q16", 0.08)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q16-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q16")

        receipts = self.base_receipts()
        receipts["q16-sf1"] = self.receipt(
            "compare_q16", "q16", 0.08, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q16 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_next_action_accounts_for_q16_coverage(self):
        receipts = {"q22-sf1": self.receipt("compare_q22", "q22", 0.20),
                    "q9-sf1": self.receipt("compare_q9", "q9", 0.30),
                    "q16-sf1": self.receipt("compare_q16", "q16", 0.08)}
        scenarios = [
            {"id": key, "query": value["query"], "scale": "sf1",
             "complexity": value["query"], "tpch_complete": True,
             "compare": f"{key}.json"}
            for key, value in receipts.items()
        ]
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["next_action"]["query"], "q21")

    def test_suite_accepts_compare_q21_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q21-sf1"] = self.receipt("compare_q21", "q21", 0.08)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q21-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q21")

        receipts = self.base_receipts()
        receipts["q21-sf1"] = self.receipt(
            "compare_q21", "q21", 0.08, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q21 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_next_action_accounts_for_q21_coverage(self):
        receipts = {"q22-sf1": self.receipt("compare_q22", "q22", 0.20),
                    "q9-sf1": self.receipt("compare_q9", "q9", 0.30),
                    "q16-sf1": self.receipt("compare_q16", "q16", 0.08),
                    "q21-sf1": self.receipt("compare_q21", "q21", 0.08)}
        scenarios = [
            {"id": key, "query": value["query"], "scale": "sf1",
             "complexity": value["query"], "tpch_complete": True,
             "compare": f"{key}.json"}
            for key, value in receipts.items()
        ]
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["next_action"]["query"], "q20")

    def test_suite_accepts_compare_q20_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q20-sf1"] = self.receipt("compare_q20", "q20", 0.08)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q20-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q20")

        receipts = self.base_receipts()
        receipts["q20-sf1"] = self.receipt(
            "compare_q20", "q20", 0.08, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q20 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_next_action_accounts_for_q20_coverage(self):
        receipts = {"q22-sf1": self.receipt("compare_q22", "q22", 0.20),
                    "q9-sf1": self.receipt("compare_q9", "q9", 0.30),
                    "q16-sf1": self.receipt("compare_q16", "q16", 0.08),
                    "q20-sf1": self.receipt("compare_q20", "q20", 0.08),
                    "q21-sf1": self.receipt("compare_q21", "q21", 0.08)}
        scenarios = [
            {"id": key, "query": value["query"], "scale": "sf1",
             "complexity": value["query"], "tpch_complete": True,
             "compare": f"{key}.json"}
            for key, value in receipts.items()
        ]
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["next_action"]["query"], "q2")

    def test_suite_accepts_compare_q2_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q2-sf1"] = self.receipt("compare_q2", "q2", 0.08)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q2-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q2")

        receipts = self.base_receipts()
        receipts["q2-sf1"] = self.receipt(
            "compare_q2", "q2", 0.08, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q2 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_all_queries_complete_requests_optimization(self):
        queries = [f"q{number}" for number in range(1, 23)]
        receipts = {}
        scenarios = []
        for index, query in enumerate(queries):
            scale = "sf1" if index % 2 == 0 else "sf2"
            key = f"{query}-{scale}"
            value = self.receipt("compare_q2", query, 0.50)
            receipts[key] = value
            scenarios.append({
                "id": key, "query": query, "scale": scale,
                "complexity": "full", "tpch_complete": True,
                "compare": f"{key}.json",
            })
        provided = receipts["q2-sf2"]
        provided["aigen"] = {
            "workload": {"probe_rows": 1000, "build_rows": 100,
                         "groups": 100, "joined_rows": 1000,
                         "sorted_merge": 1, "probe_predicates": 2,
                         "build_predicates": 0, "carried_columns": 0,
                         "build_attempts": 100, "capacity": 1024},
            "hardware": {"status": "ok", "cycles": 5000, "instructions": 8000},
        }
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(plan["summary"]["complete_tpch_queries"]), 22)
        self.assertEqual(plan["next_action"]["kind"], "optimize_or_measure")
        self.assertIn("q2-sf2", plan["next_action"]["providers"])
        self.assertTrue(plan["sota"]["general_sota"])
        self.assertEqual(
            plan["optimization_patterns"]["candidate_hypotheses"][0]["scenarios"],
            ["q2-sf2"])

        provided["aigen"]["workload"].update({
            "probe_predicates": 1, "join_ratio": 0.5,
            "groups_per_probe": 0.1, "carried_columns": 1,
        })
        result, plan = self.run_suite(receipts, scenarios=scenarios)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(plan["optimization_patterns"]["candidate_hypotheses"], [])
        self.assertEqual(plan["next_action"]["kind"], "terminal")
        self.assertEqual(plan["next_action"]["providers"], [])

    def test_pattern_rules_are_per_case_and_declarative(self):
        import optimization_patterns
        ids = [pattern["id"] for pattern in optimization_patterns.PATTERNS]
        self.assertEqual(len(ids), len(set(ids)))
        sparse = {"sorted_merge": 1, "probe_predicates": 2,
                  "build_passing_ratio": 0.001, "join_ratio": 0.001,
                  "build_predicates": 0, "carried_columns": 0,
                  "groups_per_probe": 0.0001}
        dense = {"sorted_merge": 1, "probe_predicates": 0,
                 "build_predicates": 0, "build_passing_ratio": 1.0,
                 "join_ratio": 1.0, "carried_columns": 3,
                 "groups_per_probe": 0.15}
        small = {"build_rows": 175, "groups": 175,
                 "probe_rows": 6000000}
        rare = {"sorted_merge": 1, "build_predicates": 0,
                "probe_predicates": 0, "join_ratio": 1.0,
                "build_rows": 411, "carried_columns": 1,
                "groups_per_probe": 0.1}
        tiny_merge = {"sorted_merge": 1, "build_predicates": 0,
                      "probe_predicates": 0, "build_rows": 411,
                      "probe_rows": 4141, "skip_mask": 1,
                      "probe_skip_block": 0}
        tiny_merge_promoted = dict(tiny_merge, skip_mask=0,
                                   probe_skip_block=2, match_mask=0)
        sparse_ids = {item["id"]
                      for item in optimization_patterns.evaluate_model(sparse)}
        dense_ids = {item["id"]
                     for item in optimization_patterns.evaluate_model(dense)}
        small_ids = {item["id"]
                     for item in optimization_patterns.evaluate_model(small)}
        rare_ids = {item["id"]
                    for item in optimization_patterns.evaluate_model(rare)}
        tiny_ids = {item["id"]
                    for item in optimization_patterns.evaluate_model(tiny_merge)}
        promoted_ids = {item["id"]
                        for item in optimization_patterns.evaluate_model(
                            tiny_merge_promoted)}
        self.assertIn("small_sorted_merge_skip_block", tiny_ids)
        self.assertNotIn("small_sorted_merge_skip_block", promoted_ids)
        self.assertIn("row_local_predicate_closure", sparse_ids)
        self.assertIn("sparse_sorted_merge_admission", sparse_ids)
        self.assertNotIn("row_local_predicate_closure", dense_ids)
        self.assertIn("dense_deferred_group_accum", dense_ids)
        self.assertIn("carried_attribute_fold", dense_ids)
        self.assertIn("distinct_pair_probe_count", dense_ids)
        self.assertIn("small_build_domain_fold", small_ids)
        self.assertIn("rare_dimension_closure_count", rare_ids)
        self.assertNotIn("rare_dimension_closure_count", dense_ids)
        for pattern in optimization_patterns.PATTERNS:
            self.assertTrue(pattern["conditions"])
            self.assertTrue(pattern["lever"])
            self.assertTrue(pattern["evidence"])
            self.assertTrue(pattern["doc"])

    def test_suite_emits_pattern_matches_without_promotion(self):
        receipts = self.base_receipts()
        q9 = self.receipt("compare_q9", "q9", 0.30)
        q9["aigen"] = {
            "workload": {
                "build_rows": 175, "probe_rows": 6000000, "groups": 175,
                "joined_rows": 319404, "build_attempts": 175,
                "probe_attempts": 319404, "capacity": 1048576,
                "build_predicates": 0, "probe_predicates": 1,
                "sorted_merge": 1, "carried_columns": 0, "aggregates": 1,
            },
            "hardware": {"status": "ok", "cycles": 27000000,
                         "instructions": 18000000},
        }
        receipts["q9-sf1"] = q9
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        matched = {item["id"]: item["scenarios"]
                   for item in plan["optimization_patterns"]["matched_patterns"]}
        self.assertIn("q9-sf1", matched.get("small_build_domain_fold", []))
        self.assertIn(
            "small_build_domain_fold",
            [item["id"] for item in
             plan["optimization_patterns"]["scenario_matches"]["q9-sf1"]])
        self.assertEqual(
            plan["optimization_models"]["above_margin_candidates"], [])
        self.assertEqual(plan["next_action"]["kind"], "extend_coverage")

    def test_suite_accepts_compare_q15_and_checks_its_answer(self):
        receipts = self.base_receipts()
        receipts["q15-sf1"] = self.receipt("compare_q15", "q15", 0.30)
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_queries"],
                         ["q1", "q15", "q3", "q6"])
        row = next(item for item in plan["scenarios"] if item["id"] == "q15-sf1")
        self.assertTrue(row["ok"])
        self.assertTrue(row["exact"])
        self.assertEqual(row["tool"], "compare_q15")

        receipts = self.base_receipts()
        receipts["q15-sf1"] = self.receipt(
            "compare_q15", "q15", 0.30, answer_checked_against_duckdb=False)
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("Q15 answer" in item["reason"]
                            for item in plan["unresolved"]))

    def test_suite_allows_aligned_multithread_but_rejects_mismatch(self):
        receipts = self.base_receipts()
        receipts["q3-sf1"]["protocol"]["threads"] = 4
        receipts["q3-sf1"]["engine_config"] = {"aigen_workers": 4, "duckdb_threads": 4}
        receipts["q3-sf1"]["host"]["affinity"] = [16, 17, 18, 19]
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["summary"]["distinct_threads"], [1, 4])
        row = next(item for item in plan["scenarios"] if item["id"] == "q3-sf1")
        self.assertEqual(row["threads"], 4)
        self.assertEqual(row["affinity"], [16, 17, 18, 19])

        receipts["q3-sf1"]["engine_config"]["duckdb_threads"] = 2
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("aligned" in item["reason"] for item in plan["unresolved"]))

    def test_suite_refuses_unbound_answer_or_source_or_host(self):
        receipts = self.base_receipts()
        receipts["q3-sf1"]["answer_checked_against_duckdb"] = False
        result, plan = self.run_suite(receipts)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertEqual(plan["sota"]["claim"], "insufficient-evidence")
        self.assertTrue(any("top-10" in item["reason"] for item in plan["unresolved"]))

        receipts = self.base_receipts()
        receipts["q1-sf1"]["source_identity"]["repo_digest"] = "stale"
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["source"]["matches_tree"])
        self.assertFalse(plan["sota"]["within_declared_suite"])

        receipts = self.base_receipts()
        receipts["q6-sf1"]["host"]["model"] = "Other CPU"
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["host_consistent"])
        self.assertFalse(plan["sota"]["within_declared_suite"])

        receipts = self.base_receipts()
        receipts["q6-sf2"]["host_quiet"]["verified"] = False
        result, plan = self.run_suite(receipts)
        self.assertFalse(plan["sota"]["within_declared_suite"])
        self.assertTrue(any("quiet" in item["reason"] for item in plan["unresolved"]))


if __name__ == "__main__":
    unittest.main()
