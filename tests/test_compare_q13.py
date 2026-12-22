"""Receipt guards for the paired Q13 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q13.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q13", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_count_custdist(self):
        rows = compare.parse_q13_answer("0:50005 9:6641 1:17")
        self.assertEqual(rows, [(0, 50005), (9, 6641), (1, 17)])
        for malformed in ("", "0", "0:1:2", "a:2", "0:b", "-1:2", "0:-2"):
            with self.assertRaises(ValueError):
                compare.parse_q13_answer(malformed)

    def test_query_shape(self):
        sql = compare.Q13_SQL
        self.assertIn("LEFT OUTER JOIN orders", sql)
        self.assertIn("o_comment NOT LIKE '%special%requests%'", sql)
        self.assertIn("GROUP BY c_count", sql)
        self.assertIn("ORDER BY custdist DESC, c_count DESC", sql)


if __name__ == "__main__":
    unittest.main()
