"""Receipt guards for the paired Q21 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q21.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q21", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_rank_and_numwait(self):
        rows = ((3, 12), (17, 12), (42, 1))
        text = "3:12 17:12 42:1"
        self.assertEqual(compare.parse_q21_answer(text), rows)
        self.assertEqual(compare.parse_q21_answer(""), ())
        for malformed in ("1", "x:2", "1:-2", "1:2:3", "1:2.5"):
            with self.assertRaises(ValueError):
                compare.parse_q21_answer(malformed)

    def test_canonical_answer_digest_is_order_sensitive(self):
        first = compare.answer_sha256(((1, 4), (5, 2)))
        second = compare.answer_sha256(((5, 2), (1, 4)))
        self.assertEqual(len(first), 64)
        self.assertNotEqual(first, second)

    def test_q21_query_pins_standard_shape(self):
        sql = compare.Q21_SQL
        for token in ("o_orderstatus = 'F'",
                      "l1.l_receiptdate > l1.l_commitdate",
                      "EXISTS (",
                      "l2.l_suppkey <> l1.l_suppkey",
                      "NOT EXISTS (",
                      "l3.l_suppkey <> l1.l_suppkey",
                      "l3.l_receiptdate > l3.l_commitdate",
                      "n_name = 'SAUDI ARABIA'",
                      "count(*) AS numwait",
                      "GROUP BY s_name",
                      "ORDER BY numwait DESC, s_name",
                      "LIMIT 100"):
            self.assertIn(token, sql)

    def test_export_exposes_q21_late_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location(
            "export_tpch_q21", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        build = {name for name, _, _ in export.Q21_BUILD_COLUMNS}
        probes = {name for name, _, _ in export.Q21_PROBE_COLUMNS}
        self.assertEqual(build, {"g_q21_key", "g_q21_name_rank"})
        self.assertEqual(probes, {"p_q21_suppkey"})
        self.assertIn("ROW_NUMBER() OVER (ORDER BY s_name)", export.Q21_BUILD_SQL)
        self.assertIn("n_name = 'SAUDI ARABIA'", export.Q21_BUILD_SQL)
        self.assertIn("COUNT(DISTINCT l_suppkey) AS supplier_count",
                      export.Q21_PROBE_SQL)
        self.assertIn("COUNT(DISTINCT CASE WHEN is_late = 1 THEN l_suppkey END) "
                      "AS late_supplier_count", export.Q21_PROBE_SQL)
        self.assertIn("os.supplier_count >= 2", export.Q21_PROBE_SQL)
        self.assertIn("os.late_supplier_count = 1", export.Q21_PROBE_SQL)
        self.assertIn("os.late_suppkey = l.l_suppkey", export.Q21_PROBE_SQL)
        self.assertIn("o_orderstatus = 'F'", export.Q21_PROBE_SQL)
        self.assertIn("l.is_late = 1", export.Q21_PROBE_SQL)


if __name__ == "__main__":
    unittest.main()
