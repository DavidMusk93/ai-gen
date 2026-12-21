"""Receipt guards for the paired Q8 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q8.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q8", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_year_atoms(self):
        rows = compare.parse_q8_answer("1995:100:25 1996:200:50")
        self.assertEqual(rows, [(1995, 100, 25), (1996, 200, 50)])
        for malformed in ("", "1995:100", "1995:100:25:7", "x:1:2"):
            with self.assertRaises(ValueError):
                compare.parse_q8_answer(malformed)

    def test_atoms_and_query_shape(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 1234500)
        self.assertEqual(compare.Q8_DATE_BOUNDS, (9131, 9862))
        sql = compare.Q8_SQL
        self.assertIn("r_name = 'AMERICA'", sql)
        self.assertIn("'ECONOMY ANODIZED STEEL'", sql)
        self.assertIn("nation = 'BRAZIL'", sql)
        self.assertIn("GROUP BY o_year", sql)


if __name__ == "__main__":
    unittest.main()
