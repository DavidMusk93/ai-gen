"""External exact-data and decision gates; no generated hot-path Python."""
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from export_flow import NAMES, export
from compare_flow import compare_result, compare_q6_result

ROOT = Path(__file__).resolve().parents[1]


class FlowTools(unittest.TestCase):
    def test_exact_export_and_bad_domains(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, output = Path(tmp) / "source.parquet", Path(tmp) / "out.flow"
            data = {k: v for k, v in zip(NAMES, [[10471], [23.0], [.05], [123.45], [.08], ["R"], ["F"]])}
            pq.write_table(pa.table(data), source)
            receipt = export(source, output)
            self.assertTrue(receipt["exact_reconstruction"])
            self.assertEqual(receipt["payload_bytes_per_row"], 11)
            raw = output.read_bytes()
            header = struct.unpack("<8sIIQ8Q40x", raw[:128])
            self.assertEqual(header[:4], (b"AIGFLOW1", 1, 7, 1))
            self.assertEqual(struct.unpack_from("<I", raw, header[7])[0], 12345)
            for key, value in [("l_discount", [.051]), ("l_tax", [1.01]), ("l_returnflag", ["X"]),
                               ("l_linestatus", [None])]:
                invalid = dict(data, **{key: value})
                pq.write_table(pa.table(invalid), source)
                with self.assertRaises(ValueError):
                    export(source, output)

    def test_external_mean_bound_and_integer_exactness(self):
        from decimal import Decimal as D
        row = ("A", "F", 23, D("123.45"), D("117.2775"), D("126.659700"), 23.0, 123.45, .05, 1)
        value = {"sums": [[23, 12345, 1172775, 126659700, 5, 1]] + [[0] * 6 for _ in range(5)],
                 "means": [[23.0, 123.45, .05]] + [[0] * 3 for _ in range(5)]}
        self.assertEqual(compare_result(value, [row], {("A", "F"): 5}), 0)
        value["sums"][0][0] += 1
        with self.assertRaises(RuntimeError):
            compare_result(value, [row], {("A", "F"): 5})

    def test_q6_exact_revenue_and_count(self):
        value = {"sums": [[126659700, 1]], "means": [[]]}
        compare_q6_result(value, 126659700, 1)
        value["sums"][0][0] += 1
        with self.assertRaises(RuntimeError):
            compare_q6_result(value, 126659700, 1)
        value["sums"][0] = [0, 0]
        with self.assertRaises(RuntimeError):
            compare_q6_result(value, 0, 1)

    def test_unquiet_receipt_remains_unresolved(self):
        with tempfile.TemporaryDirectory() as tmp:
            receipt, plan = Path(tmp) / "grid.json", Path(tmp) / "plan.json"
            receipt.write_text(json.dumps({"tool": "aigen_flow_grid", "host_quiet": {"verified": False},
                "protocol": {"margin_percent": 1, "order": "alternating paired", "live_lanes": 1},
                "candidates": [{"exact": True, "timed_protocol_verified": True, "destroy_mapping_growth": 0}]}))
            subprocess.run([sys.executable, str(ROOT / "scripts/auto_plan.py"), "--receipt", str(receipt),
                            "--out", str(plan)], check=True, capture_output=True)
            value = json.loads(plan.read_text())
            self.assertEqual(value["carried_forward"], [])
            self.assertEqual(value["unresolved"][0]["reason"], "host was not quiet")


if __name__ == "__main__":
    unittest.main()
