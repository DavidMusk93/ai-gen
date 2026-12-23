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


if __name__ == "__main__":
    unittest.main()
