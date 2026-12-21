"""Receipt guards for the paired Q10 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q10.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q10", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_top20_customer_atoms(self):
        rows = compare.parse_q10_answer("12:345 7:89")
        self.assertEqual(rows, [(12, 345), (7, 89)])
        for malformed in ("", "12", "12:", ":7", "x:7", "1:2:3"):
            with self.assertRaises(ValueError):
                compare.parse_q10_answer(malformed)

    def test_decimal_revenue_atoms_and_tie_order_are_exact(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 1234500)
        self.assertEqual(compare.normalize_top20([(9, 100), (3, 200), (1, 100)]),
                         [(3, 200), (1, 100), (9, 100)])

    def test_q10_query_and_bounds_pin_the_standard_shape(self):
        self.assertEqual(compare.Q10_PARAMS, [8674, 8766])
        sql = compare.Q10_SQL
        self.assertIn("c_custkey = o_custkey", sql)
        self.assertIn("l_returnflag = 'R'", sql)
        self.assertIn("ORDER BY revenue DESC", sql)
        self.assertIn("LIMIT 20", sql)
        self.assertIn("DECIMAL(15,2)", sql)


if __name__ == "__main__":
    unittest.main()
