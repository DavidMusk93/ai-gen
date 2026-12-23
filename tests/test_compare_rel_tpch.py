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

    def test_m3_queries_pin_standard_semantics(self):
        self.assertIn("l_shipdate <= DATE '1998-12-01'", compare.Q1_SQL)
        self.assertIn("sum(l_extendedprice * (1 - l_discount) * (1 + l_tax))",
                      compare.Q1_SQL)
        self.assertIn("c_mktsegment = 'BUILDING'", compare.Q3_SQL)
        self.assertIn("ORDER BY revenue DESC, o_orderdate", compare.Q3_SQL)
        self.assertIn("EXISTS (", compare.Q4_SQL)
        self.assertIn("l_discount BETWEEN 0.05 AND 0.07", compare.Q6_SQL)
        self.assertIn("l_shipmode IN ('MAIL', 'SHIP')", compare.Q12_SQL)
        self.assertIn("HAVING sum(l_quantity) > 300", compare.Q18_SQL)
        self.assertIn("p_brand = 'Brand#12'", compare.Q19_SQL)
        self.assertEqual(
            set(compare.QUERIES["q1"]["tables"]), {"lineitem"})
        self.assertEqual(
            set(compare.QUERIES["q3"]["tables"]),
            {"customer", "orders", "lineitem"},
        )
        self.assertEqual(
            set(compare.QUERIES["q18"]["tables"]),
            {"customer", "orders", "lineitem"},
        )
        self.assertEqual(
            set(compare.QUERIES["q19"]["tables"]), {"part", "lineitem"})
        self.assertIn("l_returnflag = 'R'", compare.Q10_SQL)
        self.assertIn("ORDER BY revenue DESC", compare.Q10_SQL)
        self.assertIn("n_name = 'GERMANY'", compare.Q11_SQL)
        self.assertIn("* 0.0001", compare.Q11_SQL)
        self.assertIn("DATE '1996-01-01'", compare.Q15_SQL)
        self.assertIn("max(total_revenue)", compare.Q15_SQL)
        self.assertEqual(
            set(compare.QUERIES["q10"]["tables"]),
            {"customer", "orders", "lineitem", "nation"},
        )
        self.assertEqual(
            set(compare.QUERIES["q15"]["tables"]), {"supplier", "lineitem"})

    def test_q1_float_normalization_is_canonical(self):
        line = ("N\tF\t991417.00\t1487504710.38\t1413082168.0541\t"
                "1469649223.194375\t25.516471920522985\t"
                "38284.467760848303\t0.050093426674216297\t38854")
        expected = ("N\tF\t991417.00\t1487504710.38\t1413082168.0541\t"
                    "1469649223.194375\t25.5164719205\t"
                    "38284.4677608483\t0.0500934267\t38854")
        self.assertEqual(compare.normalize_line("q1", line), expected)

    def test_m3_batch2_queries_pin_standard_semantics(self):
        self.assertIn("r_name = 'ASIA'", compare.Q5_SQL)
        self.assertIn("c_nationkey = s_nationkey", compare.Q5_SQL)
        self.assertIn("n1.n_name = 'FRANCE'", compare.Q7_SQL)
        self.assertIn("extract(year FROM l_shipdate)", compare.Q7_SQL)
        self.assertIn("r_name = 'AMERICA'", compare.Q8_SQL)
        self.assertIn("mkt_share", compare.Q8_SQL)
        self.assertIn("p_name LIKE '%green%'", compare.Q9_SQL)
        self.assertIn("o_year DESC", compare.Q9_SQL)
        self.assertIn("LEFT OUTER JOIN orders", compare.Q13_SQL)
        self.assertIn("o_comment NOT LIKE '%special%requests%'",
                      compare.Q13_SQL)
        self.assertIn("p_type LIKE 'PROMO%'", compare.Q14_SQL)
        self.assertIn("count(DISTINCT ps_suppkey)", compare.Q16_SQL)
        self.assertIn("p_type NOT LIKE 'MEDIUM POLISHED%'", compare.Q16_SQL)
        self.assertIn("avg(l_quantity)", compare.Q17_SQL)
        self.assertIn("DATE '1993-10-01'", compare.Q22_SQL)
        self.assertIn("substring(c_phone FROM 1 FOR 2)", compare.Q22_SQL)
        self.assertEqual(
            set(compare.QUERIES["q5"]["tables"]),
            {"customer", "orders", "lineitem", "supplier", "nation", "region"},
        )
        self.assertEqual(
            set(compare.QUERIES["q8"]["tables"]),
            {"part", "supplier", "lineitem", "orders", "customer", "nation",
             "region"},
        )
        self.assertEqual(
            set(compare.QUERIES["q13"]["tables"]), {"customer", "orders"})
        self.assertEqual(
            set(compare.QUERIES["q22"]["tables"]), {"customer", "orders"})

    def test_batch2_float_normalization_is_canonical(self):
        self.assertEqual(compare.normalize_line("q8", "1995\t0.123456789012"),
                         "1995\t0.1234567890")
        self.assertEqual(compare.normalize_line("q14", "16.3"),
                         "16.3000000000")
        self.assertEqual(compare.normalize_line("q17", "123.4"),
                         "123.4000000000")
        with self.assertRaises(RuntimeError):
            compare.normalize_line("q8", "1995")


if __name__ == "__main__":
    unittest.main()
