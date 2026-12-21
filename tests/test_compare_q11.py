"""Receipt guards for the paired Q11 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q11.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q11", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_two_fields(self):
        rows = compare.parse_q11_answer("1:400 6:900")
        self.assertEqual(rows, [(1, 400), (6, 900)])
        for malformed in ("", "1", "1:2:3", "a:2", "1:b"):
            with self.assertRaises(ValueError):
                compare.parse_q11_answer(malformed)

    def test_atoms_and_query_shape(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 12345)
        sql = compare.Q11_SQL
        self.assertIn("n_name = 'GERMANY'", sql)
        self.assertIn("HAVING sum(ps_supplycost * ps_availqty) >", sql)
        self.assertIn("ORDER BY value DESC", sql)


if __name__ == "__main__":
    unittest.main()
