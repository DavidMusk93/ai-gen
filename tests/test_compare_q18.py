"""Receipt guards for the paired Q18 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q18.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q18", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_five_fields(self):
        rows = compare.parse_q18_answer("1:2:3:400:500 6:7:8:900:1000")
        self.assertEqual(rows, [(1, 2, 3, 400, 500), (6, 7, 8, 900, 1000)])
        for malformed in ("", "1:2:3:4", "1:2:3:4:5:6", "a:2:3:4:5"):
            with self.assertRaises(ValueError):
                compare.parse_q18_answer(malformed)

    def test_atoms_and_query_shape(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 12345)
        sql = compare.Q18_SQL
        self.assertIn("HAVING sum(l_quantity) > 300", sql)
        self.assertIn("ORDER BY o_totalprice DESC, o_orderdate", sql)
        self.assertIn("LIMIT 100", sql)


if __name__ == "__main__":
    unittest.main()
