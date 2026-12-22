"""Receipt guards for the paired Q16 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q16.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q16", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_group_labels_and_counts(self):
        rows = ((1, 2, 3, 28), (5, 9, 49, 1))
        text = "1:2:3:28 5:9:49:1"
        self.assertEqual(compare.parse_q16_answer(text), rows)
        self.assertEqual(compare.parse_q16_answer(""), ())
        for malformed in ("1:2:3", "x:2:3:4", "1:-2:3:4", "1:2:3:4.5"):
            with self.assertRaises(ValueError):
                compare.parse_q16_answer(malformed)

    def test_canonical_answer_digest_is_order_sensitive(self):
        first = compare.answer_sha256(((1, 2, 3, 4), (5, 6, 7, 8)))
        second = compare.answer_sha256(((5, 6, 7, 8), (1, 2, 3, 4)))
        self.assertEqual(len(first), 64)
        self.assertNotEqual(first, second)

    def test_q16_query_pins_standard_shape(self):
        sql = compare.Q16_SQL
        for token in ("p_brand <> 'Brand#45'",
                      "p_type NOT LIKE 'MEDIUM POLISHED%'",
                      "p_size IN (49, 14, 23, 45, 19, 3, 36, 9)",
                      "s_comment LIKE '%Customer%Complaints%'",
                      "count(DISTINCT ps_suppkey)",
                      "GROUP BY p_brand, p_type, p_size",
                      "ORDER BY supplier_cnt DESC, p_brand, p_type, p_size"):
            self.assertIn(token, sql)

    def test_export_exposes_q16_distinct_pair_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location(
            "export_tpch_q16", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        groups = {name for name, _, _ in export.Q16_GROUP_COLUMNS}
        probes = {name for name, _, _ in export.Q16_PROBE_COLUMNS}
        self.assertEqual(groups, {"g_q16_key", "g_q16_brand_rank",
                                  "g_q16_type_rank", "g_q16_size"})
        self.assertEqual(probes, {"p_q16_group_key", "p_q16_suppkey"})
        self.assertIn("ROW_NUMBER() OVER (ORDER BY brand_rank, type_rank, p_size)",
                      export.Q16_GROUP_SQL)
        self.assertIn("SELECT DISTINCT q.brand_rank, q.type_rank, q.p_size, "
                      "CAST(ps.ps_suppkey AS INTEGER)", export.Q16_PROBE_SQL)
        self.assertIn("p_brand <> 'Brand#45'", export.Q16_GROUP_SQL)
        self.assertIn("p_type NOT LIKE 'MEDIUM POLISHED%'", export.Q16_GROUP_SQL)
        self.assertIn("s_comment LIKE '%Customer%Complaints%'",
                      export.Q16_GROUP_SQL)
        self.assertIn("ps_suppkey NOT IN (SELECT s_suppkey FROM bad_suppliers)",
                      export.Q16_GROUP_SQL)


if __name__ == "__main__":
    unittest.main()
