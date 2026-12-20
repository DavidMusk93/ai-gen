"""Parquet vertical slice: pyarrow fixture, strategy protocol and comparison receipt."""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import duckdb
import pyarrow as pa
import pyarrow.parquet as pq

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from export_flow import NAMES, export as export_flow
BINARY = ROOT / "build" / "aigen_parquet_bench"
WRITE_BINARY = ROOT / "build" / "aigen_parquet_write_bench"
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

    def test_write_bench_roundtrip_and_external_read(self):
        with tempfile.TemporaryDirectory() as directory:
            dirpath = Path(directory)
            source = dirpath / "source.parquet"
            flow = dirpath / "source.flow"
            output = dirpath / "written.parquet"
            data = {
                "l_shipdate": SHIP,
                "l_quantity": QTY,
                "l_discount": DISC,
                "l_extendedprice": PRICE,
                "l_tax": [0.01] * len(SHIP),
                "l_returnflag": ["A"] * len(SHIP),
                "l_linestatus": ["F"] * len(SHIP),
            }
            pq.write_table(pa.table({name: data[name] for name in NAMES}), source)
            export_flow(source, flow)
            for strategy in ("adaptive_snappy", "adaptive_mixed",
                             "adaptive_mixed_turbo",
                             "adaptive_mixed_turbo_scalar", "adaptive_raw",
                             "auto"):
                result = subprocess.run(
                    [str(WRITE_BINARY), str(flow), str(output), strategy],
                    capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                lines = [json.loads(line) for line in result.stdout.splitlines()
                         if line.strip()]
                ready, timed, closed = lines[0], lines[1], lines[2]
                self.assertTrue(ready["ready"] and timed["exact"] and closed["closed"])
                self.assertEqual((ready["result"]["revenue_atoms"],
                                  ready["result"]["count"]), (201045, 5))
                self.assertEqual(timed["bytes"], output.stat().st_size)
                self.assertGreater(timed["bytes"], timed["payload_bytes"])
                connection = duckdb.connect()
                connection.execute("SET threads=1")
                row = connection.execute(
                    """SELECT SUM(CAST(l_extendedprice AS DECIMAL(15,2)) *
                       CAST(l_discount AS DECIMAL(4,2))), COUNT(*)
                       FROM read_parquet(?) WHERE l_shipdate >= 8766
                       AND l_shipdate < 9131 AND l_quantity < 24
                       AND l_discount >= 0.05 AND l_discount <= 0.07""",
                    [str(output)]).fetchone()
                connection.close()
                self.assertEqual((int(row[0] * 10000), row[1]), (201045, 5))
                read_result, read_lines = run_bench(output, "auto")
                self.assertEqual(read_result.returncode, 0, read_result.stderr)
                self.assertEqual(read_lines[0]["result"],
                                 {"revenue_atoms": 201045, "count": 5})
                self.assertTrue(read_lines[1]["exact"])

    def test_write_grid_and_duckdb_comparison(self):
        with tempfile.TemporaryDirectory() as directory:
            dirpath = Path(directory)
            source = dirpath / "source.parquet"
            flow = dirpath / "source.flow"
            data = {
                "l_shipdate": SHIP, "l_quantity": QTY, "l_discount": DISC,
                "l_extendedprice": PRICE, "l_tax": [0.01] * len(SHIP),
                "l_returnflag": ["A"] * len(SHIP), "l_linestatus": ["F"] * len(SHIP),
            }
            pq.write_table(pa.table({name: data[name] for name in NAMES}), source)
            export_flow(source, flow)
            core = min(os.sched_getaffinity(0))
            grid = dirpath / "grid.json"
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "bench_parquet_write.py"),
                 "--input", str(flow), "--binary", str(WRITE_BINARY),
                 "--rounds", "3", "--core", str(core), "--out", str(grid)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            receipt = json.loads(grid.read_text())
            self.assertEqual(receipt["tool"], "aigen_parquet_write_grid")
            self.assertEqual(receipt["protocol"]["byte_budget_percent"], 5.0)
            self.assertEqual(len(receipt["candidates"]), 8)
            for candidate in receipt["candidates"]:
                self.assertTrue(candidate["exact"])
                self.assertGreater(candidate["bytes"], 0)
                self.assertEqual(len(candidate["samples_ns"]), 3)
            compare = dirpath / "compare.json"
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "compare_parquet_write.py"),
                 "--input", str(flow), "--source-parquet", str(source),
                 "--binary", str(WRITE_BINARY), "--rounds", "3",
                 "--core", str(core), "--out", str(compare)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            receipt = json.loads(compare.read_text())
            self.assertEqual(receipt["tool"], "compare_parquet_write")
            self.assertEqual(receipt["strategy"], "adaptive_mixed_turbo")
            self.assertTrue(receipt["exact"])
            self.assertEqual((receipt["revenue_atoms"], receipt["count"]), (201045, 5))
            self.assertEqual(set(receipt["median_ns"]), {"aigen", "duckdb"})
            self.assertGreater(receipt["aigen_bytes"], 0)
            self.assertGreater(receipt["duckdb_bytes"], 0)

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
