"""Optimization advisor inference and holdout regression contract."""
import json
import pathlib
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import optimization_advisor as advisor

MODEL = ROOT / "docs/models/optimization-advisor/model.json"
LEVERS = ROOT / "docs/models/optimization-advisor/levers.json"
DATASET = ROOT / "docs/models/optimization-advisor/dataset.jsonl"
REGRESSION = ROOT / "docs/models/optimization-advisor/regression-w21.json"
WAVES = ROOT / "docs/models/optimization-advisor/waves.json"
SUITE = ROOT / "docs/receipts/fullchain-opt-hostbranchless-2026-12-28/profile-suite.json"


class OptimizationAdvisorContract(unittest.TestCase):
    def test_artifact_metadata_and_shape(self):
        model = json.loads(MODEL.read_text())
        self.assertEqual(model["excluded_waves"], ["w21"])
        self.assertNotIn("w21", model["training_waves"])
        self.assertEqual(model["features"], advisor.FEATURES)
        self.assertEqual(model["actions"], advisor.ACTION_DIMS)
        self.assertIsNotNone(model.get("action_prior"))
        for head in advisor.HEADS:
            self.assertIn(head, model["heads"])
            params = model["heads"][head]
            self.assertEqual(len(params["w_x"]), len(advisor.FEATURES))
            self.assertEqual(len(params["w_a"]), len(advisor.ACTION_DIMS))
            self.assertEqual(len(params["b"]), len(advisor.FEATURES))
            self.assertEqual(len(params["b"][0]), len(advisor.ACTION_DIMS))

    def test_feature_extraction_is_generic(self):
        suite = json.loads(SUITE.read_text())
        features = advisor.scenario_features(suite)
        self.assertEqual(set(features), set(advisor.FEATURES))
        self.assertGreater(features["scan_share"], 0.4)
        self.assertGreater(features["scan_efficiency"], 0.0)
        self.assertGreaterEqual(features["group_sorted_share"], 0.0)
        self.assertLessEqual(features["scan_lazy_share"], 1.0)

    def test_predict_ranks_and_respects_implemented_levers(self):
        model = json.loads(MODEL.read_text())
        levers = json.loads(LEVERS.read_text())
        suite = json.loads(SUITE.read_text())
        features = advisor.scenario_features(suite)
        recs = advisor.recommend(model, levers, features, top_k=5)
        self.assertGreaterEqual(len(recs), 5)
        self.assertEqual([r["rank"] for r in recs[:5]], [1, 2, 3, 4, 5])
        for item in recs[:5]:
            self.assertEqual(set(item["objective_scores"]),
                             {"cpu_pipeline", "cache_utilization", "mem_power"})
            self.assertGreaterEqual(item["confidence"], 0.0)
            self.assertLessEqual(item["confidence"], 1.0)
        prior = {"raw_simd_parse", "raw_table_decode", "raw_short_digit_swar"}
        filtered = advisor.recommend(model, levers, features, top_k=3,
                                     exclude=prior)
        self.assertFalse(prior & {item["lever"] for item in filtered})

    def test_committed_regression_artifact(self):
        result = json.loads(REGRESSION.read_text())
        self.assertEqual(result["holdout_wave"], "w21")
        self.assertEqual(result["actual_lever"], "host_conj_vector_narrow_str")
        self.assertLessEqual(result["actual_lever_latency_rank"], 3)
        self.assertLessEqual(result["actual_lever_balanced_rank"], 3)
        self.assertEqual(result["paired_ab_source"],
                         "feedback/0182-w21-hostword-strin.md")

    def test_wave_metadata_has_holdout(self):
        waves = json.loads(WAVES.read_text())
        self.assertEqual(waves["holdout_wave"], "w21")
        self.assertEqual(len(waves["training_waves"]), 21)
        self.assertNotIn("w21", waves["training_waves"])
        rows = advisor.read_jsonl(DATASET)
        self.assertGreater(len(rows), 2000)
        self.assertTrue(any(row["scope"] == "suite" for row in rows))
        self.assertTrue(any(row["scope"] == "negative_trial" for row in rows))
        for scope in ("query", "native_receipt", "paired_ab", "legacy_grid",
                      "feedback_note", "domain_trial", "real_trial",
                      "real_trial_component"):
            self.assertTrue(any(row["scope"] == scope for row in rows), scope)

    def test_index_domain_scenarios_rank_index_levers(self):
        model = json.loads(MODEL.read_text())
        levers = json.loads(LEVERS.read_text())
        for domain, expected in (("fidx", "fidx"), ("pidx", "pidx")):
            scenario = {
                "domain": domain, "rows": 20000, "build_ns": 10_000_000,
                "query_ns": 2_000_000, "index_bytes": 1_000_000,
                "corpus_bytes": 2_000_000, "blocks_seen": 200,
                "blocks_skipped": 120, "candidate_rows": 2000,
            }
            features = advisor.scenario_features(scenario)
            self.assertEqual(features["domain_" + domain], 1.0)
            recs = advisor.recommend(model, levers, features, top_k=3)
            self.assertTrue(recs)
            for item in recs[:3]:
                self.assertEqual(levers["levers"][item["lever"]]["family"],
                                 expected)

    def test_holdout_regression_smoke(self):
        import contextlib
        import io
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "regression.json"
            with contextlib.redirect_stdout(io.StringIO()):
                rc = advisor.main(["regress", "--wave", "w21",
                                   "--model", str(MODEL), "--out", str(out)])
            self.assertEqual(rc, 0)
            result = json.loads(out.read_text())
        self.assertEqual(result["holdout_wave"], "w21")
        self.assertEqual(result["actual_lever"], "host_conj_vector_narrow_str")
        self.assertTrue(result["checks"]["predicted_positive"])
        self.assertLessEqual(result["actual_lever_latency_rank"], 2)
        self.assertLessEqual(result["checks"]["filter_component_error_pp"], 10.0)
        metrics = json.loads(
            (ROOT / "docs/models/optimization-advisor/metrics.json").read_text())
        self.assertIn("real_trial_eval", metrics)
        self.assertIn("feedback_cv", metrics)
        self.assertGreater(metrics["feedback_cv"]["rows"], 50)


if __name__ == "__main__":
    unittest.main()
