"""Receipt guards for the paired Q14 comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q14.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q14", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_q14_bounds_and_standard_query_shape(self):
        self.assertEqual(compare.Q14_PARAMS, [9374, 9404])
        sql = compare.Q14_SQL
        self.assertIn("PROMO%", sql)
        self.assertIn("DECIMAL(15,2)", sql)
        self.assertIn("l_shipdate >= ?", sql)
        self.assertIn("l_shipdate < ?", sql)

    def test_export_exposes_row_local_predicate_flag(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location("export_tpch", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        columns = {name: expr for name, expr, _ in export.Q14_LINEITEM_COLUMNS}
        self.assertIn("l_q14_qualifies", columns)
        expr = columns["l_q14_qualifies"]
        self.assertIn("l_shipdate >= DATE '1995-09-01'", expr)
        self.assertIn("l_shipdate < DATE '1995-10-01'", expr)


if __name__ == "__main__":
    unittest.main()
