"""Identity and idle checks shared by Q6 grid and DuckDB paired comparison."""
import os
import platform
import subprocess
import time
from pathlib import Path

from export_q6 import sha

ROOT = Path(__file__).resolve().parents[1]

from source_identity import repository_identity


class PackageEnergy:
    """Observed RAPL domains on the selected core's package; never task-only energy."""
    def __init__(self, core, root=Path("/sys/class/powercap"), package=None):
        if package is None:
            package = int(Path(f"/sys/devices/system/cpu/cpu{core}/topology/physical_package_id").read_text())
        self.package = package
        self.paths, self.ranges = {}, {}
        self.error = None
        try:
            for path in sorted(root.glob("intel-rapl:*")):
                name = (path / "name").read_text().strip()
                if name == f"package-{package}":
                    self.paths["package"] = path / "energy_uj"
                    self.ranges["package"] = int((path / "max_energy_range_uj").read_text())
                    for child in sorted(path.glob("intel-rapl:*")):
                        if (child / "name").read_text().strip() == "dram":
                            self.paths["dram"] = child / "energy_uj"
                            self.ranges["dram"] = int((child / "max_energy_range_uj").read_text())
                    break
            if not self.paths:
                self.error = "selected package energy domain not exposed"
            self.read()
        except (OSError, ValueError) as problem:
            self.error = str(problem)
            self.paths, self.ranges = {}, {}

    def read(self):
        return {name: int(path.read_text()) for name, path in self.paths.items()}

    def delta(self, before, after):
        return {name: ((after[name] - value) % self.ranges[name]) / 1000000
                for name, value in before.items()}


def cpus_for(core):
    value = Path(f"/sys/devices/system/cpu/cpu{core}/topology/thread_siblings_list").read_text().strip()
    cpus = []
    for part in value.split(","):
        ends = part.split("-")
        cpus.extend(range(int(ends[0]), int(ends[-1]) + 1))
    return cpus


def quiet(core):
    cpus = cpus_for(core)

    def snapshot():
        result = {}
        for line in Path("/proc/stat").read_text().splitlines():
            parts = line.split()
            if parts and parts[0] in {"cpu"} | {f"cpu{c}" for c in cpus}:
                v = list(map(int, parts[1:9]))
                result[parts[0]] = (sum(v), v[3] + v[4])
        return result

    first = snapshot()
    # Fixed observation interval for CPU accounting, not a readiness wait.
    time.sleep(.2)
    second = snapshot()
    idle = {}
    for name, (total, free) in first.items():
        dt, di = second[name][0] - total, second[name][1] - free
        idle[name] = di / dt if dt else 0
    return {"idle_fraction": idle, "minimum_idle": .95,
            "quiet": len(idle) == len(cpus) + 1 and all(v >= .95 for v in idle.values()),
            "loadavg": Path("/proc/loadavg").read_text().strip()}


def identity(binary, data, core):
    sources = sorted(set(ROOT.glob("include/aigen_q6*.h")) |
                     set(ROOT.glob("src/aigen_q6*.c")) |
                     set(ROOT.glob("scripts/*q6*.py")))
    model = next((line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                  if line.startswith("model name")), "unknown")
    return {"host": {"hostname": "benchmark-host", "model": model,
                     "logical_cpus": os.cpu_count(), "affinity": [core],
                     "smt_siblings": cpus_for(core), "kernel": platform.release()},
            "engine_config": {"threads": 1, "affinity": [core], "batch_rows": 2048,
                              "llvm": "14", "opt_level": 3, "exact_integer_atoms": True},
            "source_identity": {"git_head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
                                "repo_digest": repository_identity(ROOT)["repo_digest"],
                                "files_sha256": {str(p.relative_to(ROOT)): sha(p) for p in sources}},
            "binary_sha256": sha(binary), "lane_sha256": sha(ROOT.parent / "jitkit/build/libjitkit.a"),
            "data_sha256": sha(data)}
