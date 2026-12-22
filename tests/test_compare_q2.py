"""Receipt guards for the paired Q2 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q2.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q2", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_five_rank_fields(self):
        rows = ((12345, 4, 2, 1500, 3), (-250, 7, 1, 42, 0))
        text = "12345:4:2:1500:3 -250:7:1:42:0"
        self.assertEqual(compare.parse_q2_answer(text), rows)
        self.assertEqual(compare.parse_q2_answer(""), ())
        for malformed in ("1:2:3:4", "x:2:3:4:5", "1:2:3:4:5:6",
                          "1:2:3:4.5:5", "1:-2:3:4:5"):
            with self.assertRaises(ValueError):
                compare.parse_q2_answer(malformed)

    def test_canonical_answer_digest_is_order_sensitive(self):
        first = compare.answer_sha256(((100, 2, 1, 5, 0), (50, 1, 0, 7, 1)))
        second = compare.answer_sha256(((50, 1, 0, 7, 1), (100, 2, 1, 5, 0)))
        self.assertEqual(len(first), 64)
        self.assertNotEqual(first, second)

    def test_q2_query_pins_standard_shape(self):
        sql = compare.Q2_SQL
        for token in ("SELECT s_acctbal, s_name, n_name, p_partkey, p_mfgr",
                      "s_address, s_phone, s_comment",
                      "p_size = 15",
                      "p_type LIKE '%BRASS'",
                      "r_name = 'EUROPE'",
                      "SELECT min(ps_supplycost)",
                      "ps_supplycost = (",
                      "ORDER BY s_acctbal DESC, n_name, s_name, p_partkey",
                      "LIMIT 100"):
            self.assertIn(token, sql)

    def test_export_exposes_q2_argmin_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location(
            "export_tpch_q2", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        build = {name for name, _, _ in export.Q2_BUILD_COLUMNS}
        probes = {name for name, _, _ in export.Q2_PROBE_COLUMNS}
        self.assertEqual(build, {"g_q2_key", "g_q2_acctbal_cents",
                                 "g_q2_packed", "g_q2_partkey"})
        self.assertEqual(probes, {"p_q2_key"})
        self.assertIn("p_size = 15", export.Q2_WINNERS_CTE)
        self.assertIn("p_type LIKE '%BRASS'", export.Q2_WINNERS_CTE)
        self.assertIn("r_name = 'EUROPE'", export.Q2_WINNERS_CTE)
        self.assertIn("MIN(ps_supplycost)", export.Q2_WINNERS_CTE)
        self.assertIn("ep.ps_supplycost = mc.min_cost", export.Q2_WINNERS_CTE)
        self.assertIn("ROW_NUMBER() OVER (ORDER BY ep.ps_partkey, ep.ps_suppkey)",
                      export.Q2_WINNERS_CTE)
        self.assertIn("ROW_NUMBER() OVER (ORDER BY s_name)", export.Q2_BUILD_SQL)
        self.assertIn("ROW_NUMBER() OVER (ORDER BY n_name)", export.Q2_BUILD_SQL)


if __name__ == "__main__":
    unittest.main()
