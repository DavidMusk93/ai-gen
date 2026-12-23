"""Receipt guards for the native full-chain TPC-H comparison."""

import importlib.util
import pathlib
import sys
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "compare_rel_tpch.py"
sys.path.insert(0, str(SCRIPT.parent))
SPEC = importlib.util.spec_from_file_location("compare_rel_tpch", SCRIPT)
compare = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(compare)


class NativeComparisonGuards(unittest.TestCase):
    def test_q2_sql_pins_full_semantics(self):
        sql = compare.Q2_SQL
        for token in (
            "SELECT s_acctbal, s_name, n_name, p_partkey, p_mfgr",
            "s_address, s_phone, s_comment",
            "p_size = 15",
            "p_type LIKE '%BRASS'",
            "r_name = 'EUROPE'",
            "SELECT min(ps_supplycost)",
            "ps_supplycost = (",
            "ORDER BY s_acctbal DESC, n_name, s_name, p_partkey",
            "LIMIT 100",
        ):
            self.assertIn(token, sql)

    def test_q2_line_normalization_is_exact(self):
        line = "-123.4\tSupplier#1\tFRANCE\t42\tManufacturer#1\taddr\tphone\tc"
        self.assertEqual(
            compare.normalize_line("q2", line),
            "-123.40\tSupplier#1\tFRANCE\t42\tManufacturer#1\taddr\tphone\tc",
        )
        with self.assertRaises(RuntimeError):
            compare.normalize_line("q2", "1\t2")
        with self.assertRaises(RuntimeError):
            compare.normalize_line("q2", "bad\t1\t2\t3\t4\t5\t6\t7")

    def test_q2_tables_match_raw_manifest_contract(self):
        self.assertEqual(
            set(compare.QUERIES["q2"]["tables"]),
            {"part", "supplier", "nation", "region", "partsupp"},
        )

    def test_q20_q21_sql_pin_standard_semantics(self):
        for token in ("p_name LIKE 'forest%'",
                      "ps_availqty > (",
                      "0.5 * sum(l_quantity)",
                      "l_shipdate >= date '1994-01-01'",
                      "l_shipdate < date '1995-01-01'",
                      "n_name = 'CANADA'",
                      "ORDER BY s_name"):
            self.assertIn(token, compare.Q20_SQL)
        for token in ("o_orderstatus = 'F'",
                      "l1.l_receiptdate > l1.l_commitdate",
                      "EXISTS (",
                      "NOT EXISTS (",
                      "l2.l_suppkey <> l1.l_suppkey",
                      "l3.l_receiptdate > l3.l_commitdate",
                      "n_name = 'SAUDI ARABIA'",
                      "ORDER BY numwait DESC, s_name"):
            self.assertIn(token, compare.Q21_SQL)
        self.assertEqual(
            set(compare.QUERIES["q20"]["tables"]),
            {"part", "supplier", "nation", "partsupp", "lineitem"},
        )
        self.assertEqual(
            set(compare.QUERIES["q21"]["tables"]),
            {"lineitem", "orders", "supplier", "nation"},
        )


if __name__ == "__main__":
    unittest.main()
