"""Receipt guards for the paired Q9 comparison."""

import importlib.util
import pathlib
import sys
import unittest
from decimal import Decimal

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_q9.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_q9", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class ComparisonGuards(unittest.TestCase):
    def test_answer_parser_keeps_nation_year_and_signed_atoms(self):
        self.assertEqual(compare.parse_q9_answer("0:1998:12345 1:1997:-250"),
                         ((0, 1998, 12345), (1, 1997, -250)))
        self.assertEqual(compare.parse_q9_answer(""), ())
        for malformed in ("0:1998", "x:1998:1", "0:x:1", "0:1998:1.5",
                          "-1:1998:1"):
            with self.assertRaises(ValueError):
                compare.parse_q9_answer(malformed)

    def test_scale_10000_atoms_are_exact(self):
        self.assertEqual(compare.duckdb_atoms(Decimal("123.4567")), 1234567)
        self.assertEqual(compare.duckdb_atoms(Decimal("-0.0001")), -1)

    def test_q9_query_pins_standard_shape(self):
        sql = compare.Q9_SQL
        for token in ("p_name LIKE '%green%'", "s_suppkey = l_suppkey",
                      "ps_partkey = l_partkey", "o_orderkey = l_orderkey",
                      "s_nationkey = n_nationkey", "ORDER BY n_name, o_year DESC"):
            self.assertIn(token, sql)
        self.assertIn("l_extendedprice * (1 - l_discount)", sql)
        self.assertIn("ps_supplycost * l_quantity", sql)

    def test_export_exposes_q9_group_and_profit_closure(self):
        export_path = SCRIPT.parent / "export_tpch.py"
        export_spec = importlib.util.spec_from_file_location("export_tpch_q9", export_path)
        export = importlib.util.module_from_spec(export_spec)
        export_spec.loader.exec_module(export)
        lines = {name: expr for name, expr, _ in export.Q9_LINEITEM_COLUMNS}
        self.assertIn("l_q9_group_key", lines)
        self.assertIn("l_q9_green", lines)
        self.assertIn("l_q9_amount_atoms", lines)
        groups = {name: expr for name, expr, _ in export.Q9_GROUP_COLUMNS}
        self.assertIn("g_q9_key", groups)
        self.assertIn("ROW_NUMBER() OVER (ORDER BY n_name)", export.Q9_GROUP_SQL)
        sql = export.Q9_LINEITEM_SQL
        self.assertIn("p_name LIKE '%green%'", sql)
        self.assertIn("ps.ps_partkey = l.l_partkey", sql)
        self.assertIn("ps.ps_suppkey = l.l_suppkey", sql)
        self.assertIn("1998 - b.o_year", sql)


if __name__ == "__main__":
    unittest.main()
