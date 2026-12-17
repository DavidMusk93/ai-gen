"""Real Arrow export must reject lossy decimal, NULL and domain violations."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from export_q6 import export
from q6_protocol import PackageEnergy


class ExportContract(unittest.TestCase):
    def write(self, directory, changed=None):
        values = {"l_shipdate": [8766, 9131], "l_quantity": [23., 24.],
                  "l_discount": [.05, .07], "l_extendedprice": [1.01, 42949672.95]}
        if changed:
            values.update(changed)
        source = Path(directory) / "source.parquet"
        pq.write_table(pa.table(values), source)
        return source

    def test_exact_aligned_bytes(self):
        with tempfile.TemporaryDirectory() as d:
            output = Path(d) / "q6.aigen"
            value = export(self.write(d), output)
            self.assertTrue(value["exact_reconstruction"])
            data = output.read_bytes()
            header = struct.unpack("<8sIIQ4Q8x", data[:64])
            self.assertEqual(header, (b"AIGQ6V1\0", 1, 4, 2, 64, 128, 192, 256))
            self.assertEqual(struct.unpack("<2I", data[256:264]), (101, 4294967295))

    def test_loss_null_and_domains_are_rejected(self):
        for changed in ({"l_discount": [.051, .07]}, {"l_quantity": [None, 24.]},
                        {"l_shipdate": [-1, 9131]}, {"l_quantity": [256., 24.]},
                        {"l_extendedprice": [1., 42949672.96]}):
            with tempfile.TemporaryDirectory() as d:
                with self.assertRaises(ValueError):
                    export(self.write(d, changed), Path(d) / "q6.aigen")

    def test_package_attribution_and_energy_wrap(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "intel-rapl:3"
            path.mkdir()
            (path / "name").write_text("package-7")
            (path / "energy_uj").write_text("90")
            (path / "max_energy_range_uj").write_text("100")
            energy = PackageEnergy(0, root=Path(d), package=7)
            before = energy.read()
            (path / "energy_uj").write_text("10")
            self.assertEqual(energy.delta(before, energy.read()), {"package": .000020})
            self.assertEqual(PackageEnergy(0, root=Path(d), package=0).paths, {})


if __name__ == "__main__":
    unittest.main()
