"""Receipt guards for the paired Q7 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q7.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q7", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_nations_year_atoms(self):
        rows = compare.parse_q7_answer(
            "FRANCE:GERMANY:1995:100 GERMANY:FRANCE:1996:200")
        self.assertEqual(rows, [("FRANCE", "GERMANY", 1995, 100),
                                ("GERMANY", "FRANCE", 1996, 200)])
        for malformed in ("", "FRANCE:GERMANY:1995", "A:B:C:1"):
            with self.assertRaises(ValueError):
                compare.parse_q7_answer(malformed)

    def test_atoms_and_query_shape(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 1234500)
        self.assertEqual(compare.Q7_DATE_BOUNDS, (9131, 9862))
        sql = compare.Q7_SQL
        self.assertIn("n1.n_name = 'FRANCE'", sql)
        self.assertIn("n2.n_name = 'GERMANY'", sql)
        self.assertIn("GROUP BY supp_nation, cust_nation, l_year", sql)
        self.assertIn("ORDER BY supp_nation, cust_nation, l_year", sql)


if __name__ == "__main__":
    unittest.main()
