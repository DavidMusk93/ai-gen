"""Receipt guards for the paired Q12 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q12.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q12", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_high_low_counts(self):
        self.assertEqual(compare.parse_q12_answer("7391:11047"), (7391, 11047))
        for malformed in ("", "12", "12:", ":7", "x:7", "1:2:3"):
            with self.assertRaises(ValueError):
                compare.parse_q12_answer(malformed)

    def test_single_answer_parser_keeps_four_counts(self):
        self.assertEqual(compare.parse_q12_single_answer("7391:11047:7387:11073"),
                         {"MAIL": (7391, 11047), "SHIP": (7387, 11073)})
        for malformed in ("", "1:2:3", "x:2:3:4", "1:2:3:4:5"):
            with self.assertRaises(ValueError):
                compare.parse_q12_single_answer(malformed)

    def test_passes_and_query_pin_the_standard_shape(self):
        self.assertEqual(compare.Q12_PASSES, {1: "MAIL", 2: "SHIP"})
        sql = compare.Q12_SQL
        self.assertIn("l_shipmode IN ('MAIL', 'SHIP')", sql)
        self.assertIn("l_commitdate < l_receiptdate", sql)
        self.assertIn("l_shipdate < l_commitdate", sql)
        self.assertIn("o_orderdate < DATE '1995-01-01'", sql)
        self.assertIn("ORDER BY l_shipmode", sql)

    def test_export_exposes_row_local_predicate_flag(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location("export_tpch", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        columns = {name: expr for name, expr, _ in export.Q12_LINEITEM_COLUMNS}
        self.assertIn("l_q12_qualifies", columns)
        expr = columns["l_q12_qualifies"]
        self.assertIn("l_shipmode IN ('MAIL','SHIP')", expr)
        self.assertIn("l_receiptdate >= DATE '1994-01-01'", expr)
        self.assertIn("l_commitdate < l_receiptdate", expr)
        self.assertIn("l_shipdate < l_commitdate", expr)


if __name__ == "__main__":
    unittest.main()
