"""Receipt guards for the paired Q22 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q22.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q22", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_country_count_and_cents(self):
        self.assertEqual(compare.parse_q22_answer("13:2:12345 31:1:99"),
                         ((13, 2, 12345), (31, 1, 99)))
        self.assertEqual(compare.parse_q22_answer(""), ())
        for malformed in ("13:2", "13:x:5", "-1:2:3", "13:2:3:4"):
            with self.assertRaises(ValueError):
                compare.parse_q22_answer(malformed)

    def test_decimal_cents_are_exact(self):
        self.assertEqual(compare.duckdb_cents(Decimal("123.45")), 12345)
        self.assertEqual(compare.duckdb_cents(Decimal("-0.01")), -1)

    def test_q22_query_pins_standard_shape(self):
        sql = compare.Q22_SQL
        self.assertIn("substr(c_phone, 1, 2)", sql)
        self.assertIn("NOT EXISTS", sql)
        self.assertIn("o_orderdate >= DATE '1993-01-01'", sql)
        self.assertIn("o_orderdate < DATE '1994-01-01'", sql)
        self.assertIn("AVG(c_acctbal)", sql)

    def test_export_exposes_q22_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location("export_tpch_q22", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        columns = {name: expr for name, expr, _ in export.Q22_CUSTOMER_COLUMNS}
        self.assertIn("c_cntrycode", columns)
        self.assertIn("c_acctbal_cents", columns)
        self.assertIn("c_q22_qualifies", columns)
        sql = export.Q22_CUSTOMER_SQL
        self.assertIn("AVG(c_acctbal)", sql)
        self.assertIn("NOT EXISTS", sql)
        self.assertIn("DATE '1993-01-01'", sql)
        self.assertIn("DATE '1994-01-01'", sql)


if __name__ == "__main__":
    unittest.main()
