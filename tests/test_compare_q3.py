"""Receipt and configuration guards for the paired Q3 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q3.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q3", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_workers_come_from_owner_prefix(self):
        self.assertEqual(compare.candidate_workers("shared2_slots_lowhash_pf4"), 2)
        self.assertEqual(compare.candidate_workers("baseline"), 1)
        with self.assertRaises(ValueError):
            compare.candidate_workers("prefetch4")

    def test_unaligned_threads_are_refused(self):
        with self.assertRaises(ValueError):
            compare.check_parallelism("shared4_slots_lowhash", 2)
        compare.check_parallelism("shared4_slots_lowhash", 4)

    def test_core_ranges_match_thread_count(self):
        self.assertEqual(compare.cores_for(16, 1), [16])
        self.assertEqual(compare.cores_for(16, 4), [16, 17, 18, 19])
        with self.assertRaises(ValueError):
            compare.cores_for(compare.os.cpu_count(), 2)

    def test_paired_stats_keep_round_order(self):
        stats = compare.paired_stats([4, 12, 6], [8, 6, 12])
        self.assertEqual(stats["ratios"], [0.5, 2.0, 0.5])
        self.assertEqual(stats["aigen_wins"], 2)
        self.assertEqual(stats["median_ratio"], 0.5)
        self.assertAlmostEqual(stats["aigen_relative_mad"], 1 / 3)

    def test_old_or_failed_timed_protocol_cannot_be_compared(self):
        valid = {"exact": True, "timed_protocol_verified": True, "median_ns": 10}
        compare.verify_grid_entry(valid)
        for field, value in (("exact", False), ("timed_protocol_verified", False),
                             ("median_ns", 0)):
            with self.assertRaises(ValueError):
                compare.verify_grid_entry(dict(valid, **{field: value}))
        with self.assertRaises(ValueError):
            compare.verify_grid_entry({"exact": True, "median_ns": 10})

    def test_full_q3_query_binds_customer_segment(self):
        sql, params = compare.query_spec(True, 9203, "BUILDING")
        self.assertIn("customer", sql)
        self.assertIn("c_mktsegment", sql)
        self.assertEqual(params, ["BUILDING", 9203, 9203])
        sql, params = compare.query_spec(False, 9203, "BUILDING")
        self.assertNotIn("customer", sql)
        self.assertEqual(params, [9203, 9203])


if __name__ == "__main__":
    unittest.main()
