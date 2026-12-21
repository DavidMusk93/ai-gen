"""Receipt guards for the paired Q19 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q19.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q19", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_branch_parser_is_exact_integer(self):
        self.assertEqual(compare.parse_q19_answer("123456"), 123456)
        for malformed in ("", "abc", "12.5", "1 2"):
            with self.assertRaises(ValueError):
                compare.parse_q19_answer(malformed)

    def test_decimal_revenue_atoms_are_exact(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.45")), 1234500)
        self.assertEqual(compare.Q19_BRANCHES, (1, 2, 3))

    def test_q19_query_pins_three_disjoint_branches(self):
        sql = compare.Q19_SQL
        for brand in ("Brand#12", "Brand#23", "Brand#34"):
            self.assertIn(brand, sql)
        self.assertIn("l_shipmode IN ('AIR', 'AIR REG')", sql)
        self.assertIn("l_shipinstruct = 'DELIVER IN PERSON'", sql)
        self.assertIn("DECIMAL(15,2)", sql)
        self.assertEqual(sql.count("OR\n"), 2)


if __name__ == "__main__":
    unittest.main()
