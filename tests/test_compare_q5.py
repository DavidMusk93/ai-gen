"""Receipt guards for the paired Q5 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q5.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q5", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_nation_atoms(self):
        rows = compare.parse_q5_answer("8:555020411697 21:552950869967")
        self.assertEqual(rows, [(8, 555020411697), (21, 552950869967)])
        for malformed in ("", "8", "8:1:2", "a:2", "8:b"):
            with self.assertRaises(ValueError):
                compare.parse_q5_answer(malformed)

    def test_atoms_and_query_shape(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.4567")), 1234567)
        self.assertEqual(compare.Q5_DATE_BOUNDS, (8766, 9131))
        sql = compare.Q5_SQL
        self.assertIn("c.c_nationkey = s.s_nationkey", sql)
        self.assertIn("r.r_name = 'ASIA'", sql)
        self.assertIn("GROUP BY n_name", sql)
        self.assertIn("ORDER BY revenue DESC", sql)


if __name__ == "__main__":
    unittest.main()
