"""Receipt guards for the paired Q15 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q15.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q15", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_winner_and_exact_atoms(self):
        self.assertEqual(compare.parse_q15_answer("42:123456789012"), (42, 123456789012))
        for malformed in ("", "42", "42:", ":7", "x:7", "1:2:3"):
            with self.assertRaises(ValueError):
                compare.parse_q15_answer(malformed)

    def test_decimal_revenue_atoms_are_exact(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 1234500)
        self.assertEqual(compare.duckdb_atoms("0.01"), 100)

    def test_q15_query_and_bounds_pin_the_standard_shape(self):
        self.assertEqual(compare.Q15_PARAMS, [9496, 9587])
        sql = compare.Q15_SQL
        self.assertIn("revenue0", sql)
        self.assertIn("max(total_revenue)", sql)
        self.assertIn("ORDER BY s_suppkey", sql)
        self.assertIn("DECIMAL(15,2)", sql)

    def test_export_exposes_row_local_predicate_flag(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location("export_tpch", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        columns = {name: expr for name, expr, _ in export.Q15_LINEITEM_COLUMNS}
        self.assertIn("l_q15_qualifies", columns)
        expr = columns["l_q15_qualifies"]
        self.assertIn("l_shipdate >= DATE '1996-01-01'", expr)
        self.assertIn("l_shipdate < DATE '1996-04-01'", expr)


if __name__ == "__main__":
    unittest.main()
