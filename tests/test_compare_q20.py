"""Receipt guards for the paired Q20 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q20.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q20", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_name_and_address_ranks(self):
        rows = ((3, 12), (17, 4), (42, 9))
        text = "3:12 17:4 42:9"
        self.assertEqual(compare.parse_q20_answer(text), rows)
        self.assertEqual(compare.parse_q20_answer(""), ())
        for malformed in ("1", "x:2", "1:-2", "1:2:3", "1:2.5"):
            with self.assertRaises(ValueError):
                compare.parse_q20_answer(malformed)

    def test_canonical_answer_digest_is_order_sensitive(self):
        first = compare.answer_sha256(((1, 4), (5, 2)))
        second = compare.answer_sha256(((5, 2), (1, 4)))
        self.assertEqual(len(first), 64)
        self.assertNotEqual(first, second)

    def test_q20_query_pins_standard_shape(self):
        sql = compare.Q20_SQL
        for token in ("SELECT s_name, s_address",
                      "s_suppkey IN (",
                      "p_name LIKE 'forest%'",
                      "ps_availqty > (",
                      "SELECT 0.5 * sum(l_quantity)",
                      "l_shipdate >= date '1994-01-01'",
                      "l_shipdate < date '1995-01-01'",
                      "n_name = 'CANADA'",
                      "ORDER BY s_name"):
            self.assertIn(token, sql)

    def test_export_exposes_q20_threshold_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location(
            "export_tpch_q20", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        build = {name for name, _, _ in export.Q20_BUILD_COLUMNS}
        probes = {name for name, _, _ in export.Q20_PROBE_COLUMNS}
        self.assertEqual(build, {"g_q20_key", "g_q20_name_rank",
                                 "g_q20_addr_rank"})
        self.assertEqual(probes, {"p_q20_suppkey"})
        self.assertIn("ROW_NUMBER() OVER (ORDER BY s_name)", export.Q20_BUILD_SQL)
        self.assertIn("ROW_NUMBER() OVER (ORDER BY s_address, s_suppkey)",
                      export.Q20_BUILD_SQL)
        self.assertIn("n_name = 'CANADA'", export.Q20_BUILD_SQL)
        self.assertIn("p_name LIKE 'forest%'", export.Q20_PROBE_SQL)
        self.assertIn("DATE '1994-01-01'", export.Q20_PROBE_SQL)
        self.assertIn("DATE '1995-01-01'", export.Q20_PROBE_SQL)
        self.assertIn("SUM(CAST(ROUND(l_quantity * 100) AS BIGINT))",
                      export.Q20_PROBE_SQL)
        self.assertIn("CAST(ps.ps_availqty AS BIGINT) * 200 > q.qty_cents",
                      export.Q20_PROBE_SQL)
        self.assertIn("SELECT DISTINCT CAST(ps.ps_suppkey AS INTEGER)",
                      export.Q20_PROBE_SQL)


if __name__ == "__main__":
    unittest.main()
