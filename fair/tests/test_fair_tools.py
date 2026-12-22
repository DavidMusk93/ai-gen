#!/usr/bin/env python3
"""Small raw-TSV fixtures for the input-aligned Q2/Q20/Q21 arm."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build/aigen_fair_bench"
FIXTURES = {
    "q2": {
        "part.tsv": "1\t15\tSTANDARD BRASS\tManufacturer#1\n",
        "supplier.tsv": "1\tS1\tAddr1\t1\tPhone1\t10.00\tComment1\n"
                        "2\tS2\tAddr2\t1\tPhone2\t20.00\tComment2\n",
        "nation.tsv": "1\tNation1\t1\n",
        "region.tsv": "1\tEUROPE\n",
        "partsupp.tsv": "1\t1\t5.00\n1\t2\t5.00\n",
        "expected": "20.00\tS2\tNation1\t1\tManufacturer#1\tAddr2\tPhone2\tComment2\n"
                    "10.00\tS1\tNation1\t1\tManufacturer#1\tAddr1\tPhone1\tComment1\n",
    },
    "q20": {
        "part.tsv": "1\tforest green\n",
        "supplier.tsv": "1\tS1\tAddr1\t1\n2\tS2\tAddr2\t2\n",
        "nation.tsv": "1\tCANADA\n2\tBRAZIL\n",
        "partsupp.tsv": "1\t1\t10\n",
        "lineitem.tsv": "1\t1\t1994-01-01\t19.00\n",
        "expected": "S1\tAddr1\n",
    },
    "q21": {
        "lineitem.tsv": "1\t1\t1994-01-01\t1994-02-01\n"
                        "1\t2\t1994-01-01\t1994-01-01\n",
        "orders.tsv": "1\tF\n",
        "supplier.tsv": "1\tS1\t1\n2\tS2\t2\n",
        "nation.tsv": "1\tSAUDI ARABIA\n2\tBRAZIL\n",
        "expected": "S1\t1\n",
    },
}


class FairToolTest(unittest.TestCase):
    def exercise(self, query):
        fixture = FIXTURES[query]
        with tempfile.TemporaryDirectory() as temporary:
            raw_dir = Path(temporary)
            output = raw_dir / "answer.tsv"
            for name, content in fixture.items():
                if name != "expected":
                    (raw_dir / name).write_text(content)
            result = subprocess.run(
                [str(BINARY), str(raw_dir), query, str(output)],
                capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            payload = json.loads(result.stdout.splitlines()[-1])
            self.assertEqual(payload["query"], query)
            self.assertGreater(payload["elapsed_ns"], 0)
            self.assertEqual(output.read_text(), fixture["expected"])

    def test_q2_fixture(self):
        self.exercise("q2")

    def test_q20_fixture(self):
        self.exercise("q20")

    def test_q21_fixture(self):
        self.exercise("q21")


if __name__ == "__main__":
    unittest.main()
