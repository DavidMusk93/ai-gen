"""Flow benchmark identity and one-lane NDJSON lifecycle, outside timed C work."""
import json
import os
import subprocess

from export_q6 import sha
from q6_protocol import ROOT, PackageEnergy, identity as q6_identity, quiet
from source_identity import repository_identity

STRATEGIES = ("direct", "masked", "packed", "vector", "vector_base",
              "vector_pack", "vector_mask8", "vector_unroll", "vector_mul32",
              "vector_singlepack")


def identity(binary, data, core):
    value = q6_identity(binary, data, core)
    sources = sorted(set(ROOT.glob("include/aigen_flow*.h")) |
                     set(ROOT.glob("src/aigen_flow*.c")) |
                     set(ROOT.glob("scripts/*flow*.py")) |
                     {ROOT / "include/aigen_region_perf.h", ROOT / "scripts/q6_protocol.py",
                      ROOT / "scripts/export_q6.py", ROOT / "scripts/auto_plan.py", ROOT / "Makefile"})
    value["source_identity"]["files_sha256"] = {str(p.relative_to(ROOT)): sha(p) for p in sources}
    value["source_identity"]["repo_digest"] = repository_identity(ROOT)["repo_digest"]
    value["engine_config"].update({"input_schema": "AIGFLOW1", "target": "native",
                                    "strict_f64_means": True, "max_groups": 8, "max_sums": 8})
    value["schema_sha256"] = sha(ROOT / "include/aigen_flow.h")
    value["plans_sha256"] = sha(ROOT / "src/aigen_flow_plan.c")
    return value


class FlowSession:
    def __init__(self, binary, data, query, strategy, core, allocator=None):
        args = [str(binary), str(data), query, strategy]
        if allocator is not None:
            args.append(allocator)
        args.append("serve")
        self.process = subprocess.Popen(args, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True,
                                        preexec_fn=lambda: os.sched_setaffinity(0, {core}))
        try:
            self.ready = self.read()
            if self.ready.get("ready") is not True or self.ready.get("exact") is not True:
                raise RuntimeError("flow lane did not prepare exact results")
        except BaseException:
            self.abort()
            raise

    def memory(self):
        result = {}
        try:
            with open(f"/proc/{self.process.pid}/status") as handle:
                for line in handle:
                    key = line.split(":", 1)[0]
                    if key in {"VmRSS", "VmHWM", "RssAnon", "RssFile", "RssShmem"}:
                        result[key.lower() + "_bytes"] = int(line.split()[1]) * 1024
            with open(f"/proc/{self.process.pid}/smaps_rollup") as handle:
                for line in handle:
                    key = line.split(":", 1)[0]
                    if key in {"Rss", "Pss", "AnonHugePages"}:
                        result[key.lower() + "_bytes"] = int(line.split()[1]) * 1024
        except OSError as exc:
            raise RuntimeError(f"flow lane memory read failed: {exc}") from exc
        return result

    def read(self):
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError("flow protocol ended unexpectedly")
        return json.loads(line)

    def run(self):
        self.process.stdin.write("run\n")
        self.process.stdin.flush()
        value = self.read()
        if value.get("exact") is not True or value.get("elapsed_ns", 0) <= 0:
            raise RuntimeError("flow timed execution failed exactness/protocol")
        if (value["sums"], value["means"]) != (self.ready["sums"], self.ready["means"]):
            raise RuntimeError("flow result changed after preparation")
        return value

    def close(self):
        try:
            self.process.stdin.close()
            closed = self.read()
            self.process.wait(timeout=30)
            if self.process.returncode or closed.get("closed") is not True or closed.get("destroy_mapping_growth") != 0:
                raise RuntimeError("flow lane failed zero-mapping teardown")
            return closed
        except BaseException:
            self.abort()
            raise

    def abort(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=30)


def statistics(values):
    from statistics import median
    middle = median(values)
    return middle, median(abs(v - middle) for v in values) / middle if middle else 1
