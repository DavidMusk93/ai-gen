"""Receipt guards for the paired Q17 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q17.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q17", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_sum_cents(self):
        self.assertEqual(compare.parse_q17_answer("243884238"), 243884238)
        for malformed in ("", "1.5", "-1", "1:2", "abc"):
            with self.assertRaises(ValueError):
                compare.parse_q17_answer(malformed)

    def test_query_shape(self):
        sql = compare.Q17_SQL
        self.assertIn("p_brand = 'Brand#23'", sql)
        self.assertIn("p_container = 'MED BOX'", sql)
        self.assertIn("0.2 * avg(l_quantity)", sql)
        self.assertIn("sum(l_extendedprice) / 7.0", sql)


if __name__ == "__main__":
    unittest.main()
