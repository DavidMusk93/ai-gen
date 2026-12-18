"""A late-stage measured improvement must use the predeclared decision margin."""
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "auto_plan.py"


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


if __name__ == "__main__":
    unittest.main()
