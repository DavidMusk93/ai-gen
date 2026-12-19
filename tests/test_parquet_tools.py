"""Parquet vertical slice: pyarrow fixture, strategy protocol and comparison receipt."""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build" / "aigen_parquet_bench"
SHIP = [8766, 9131, 8765, 9000, 8766, 9000, 9000, 9130, 8766, 9131, 8700, 9000]
QTY = [23.0, 10.0, 10.0, 24.0, 22.0, 5.0, 23.0, 10.0, 24.0, 1.0, 10.0, 23.0]
PRICE = [10.00, 20.00, 30.00, 40.00, 50.25, 60.10,
         70.00, 80.99, 90.00, 100.00, 110.00, 120.45]
DISC = [0.05, 0.05, 0.05, 0.05, 0.07, 0.06,
        0.04, 0.05, 0.06, 0.07, 0.05, 0.07]


def write_fixture(path, nullable=False):
    schema = pa.schema([
        pa.field("l_shipdate", pa.int32(), nullable=nullable),
        pa.field("l_quantity", pa.float64(), nullable=nullable),
        pa.field("l_extendedprice", pa.float64(), nullable=nullable),
        pa.field("l_discount", pa.float64(), nullable=nullable),
    ])
    table = pa.table({"l_shipdate": SHIP, "l_quantity": QTY,
                      "l_extendedprice": PRICE, "l_discount": DISC}, schema=schema)
    pq.write_table(table, path, compression="snappy",
                   use_dictionary=["l_shipdate", "l_quantity", "l_discount"],
                   row_group_size=6, data_page_version="1.0")


def run_bench(path, strategy):
    result = subprocess.run([str(BINARY), str(path), "q6", strategy],
                            capture_output=True, text=True)
    lines = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    return result, lines


class ParquetTools(unittest.TestCase):
    def test_two_row_groups_fused_and_eager_exact(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fixture.parquet"
            write_fixture(path)
            for requested, expected in (("auto", "fused_dict"),
                                        ("fused", "fused_dict"),
                                        ("eager", "eager_compact")):
                result, lines = run_bench(path, requested)
                self.assertEqual(result.returncode, 0, result.stderr)
                ready = lines[0]
                self.assertTrue(ready["ready"] and ready["exact"])
                self.assertEqual(ready["strategy"], expected)
                self.assertEqual(ready["recommended"], "fused_dict")
                self.assertEqual(ready["row_groups"], 2)
                self.assertEqual(ready["result"], {"revenue_atoms": 201045, "count": 5})
                self.assertTrue(lines[1]["exact"])
                self.assertEqual((lines[1]["revenue_atoms"], lines[1]["count"]),
                                 (201045, 5))
                self.assertTrue(lines[-1]["closed"])
                by_name = {column["name"]: column for column in ready["column_features"]}
                self.assertTrue(by_name["l_shipdate"]["dictionary_encoded"])
                self.assertTrue(by_name["l_extendedprice"]["plain_encoded"])

    def test_nullable_schema_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "nullable.parquet"
            write_fixture(path, nullable=True)
            result, lines = run_bench(path, "auto")
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(lines, [])
            self.assertIn("required", result.stderr)

    def test_comparison_script_receipt(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fixture.parquet"
            out = Path(directory) / "compare.json"
            write_fixture(path)
            core = min(os.sched_getaffinity(0))
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "compare_parquet_q6.py"),
                 "--parquet", str(path), "--binary", str(BINARY),
                 "--rounds", "3", "--core", str(core), "--out", str(out)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            receipt = json.loads(out.read_text())
            self.assertEqual(receipt["tool"], "compare_parquet_q6")
            self.assertEqual(receipt["selected_strategy"], "fused_dict")
            self.assertTrue(receipt["exact"])
            self.assertEqual(receipt["revenue_atoms"], 201045)
            self.assertEqual(receipt["count"], 5)
            self.assertEqual(receipt["protocol"]["order"], "alternating paired")
            self.assertEqual(set(receipt["median_ns"]), {"aigen", "eager", "duckdb"})
            self.assertEqual(set(receipt["samples_ns"]), {"aigen", "eager", "duckdb"})
            self.assertIn("repo_digest", receipt["source_identity"])


if __name__ == "__main__":
    unittest.main()
