"""Unit tests for the external Linux memory sampler."""
import importlib.util
import os
from pathlib import Path
import tempfile
import sys
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location(
    "memory_regression", Path(__file__).resolve().parents[1] / "scripts/memory-regression.py")
benchmark = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(benchmark)


class MemoryRegressionTest(unittest.TestCase):
    def test_smaps_rollup(self):
        fixture = """001-002 ---p 00000000 00:00 0 [rollup]
Rss: 100 kB
Pss: 60 kB
Private_Clean: 10 kB
Private_Dirty: 20 kB
SwapPss: 3 kB
"""
        with patch.object(Path, "read_text", return_value=fixture):
            self.assertEqual(benchmark.read_memory(1),
                             dict(rss=100, pss=60, private=30, swap_pss=3))

    def test_missing_process_and_incomplete_sample(self):
        with patch.object(Path, "read_text", side_effect=FileNotFoundError):
            self.assertIsNone(benchmark.read_memory(1))
        with patch.object(Path, "read_text", return_value="Rss: 2 kB\n"):
            self.assertIsNone(benchmark.read_memory(1))

    def test_isolated_profile(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with patch.dict(os.environ, {"DBUS_SESSION_BUS_ADDRESS": "synthetic"}):
                env = benchmark.isolated_env(root, "offscreen")
            self.assertNotIn("DBUS_SESSION_BUS_ADDRESS", env)
            self.assertEqual(env["QT_QPA_PLATFORM"], "offscreen")
            for key in ("HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME",
                        "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "TMPDIR"):
                self.assertEqual(Path(env[key]).parent, root)
                self.assertEqual(Path(env[key]).stat().st_mode & 0o777, 0o700)

    def test_median_and_relative_report(self):
        def run(n):
            return {"sampled_peak": {key: n for key in benchmark.METRICS}, "kernel_peak_rss": n}
        baseline = benchmark.summarize([run(1024), run(1024), run(9000)])
        candidate = benchmark.summarize([run(2048)])
        report = benchmark.report({"A": {"work": baseline}, "B": {"work": candidate}})
        self.assertIn("| work | sampled_peak | pss | A | 1.00 MiB | 1.00–8.79 | 3/3 | +0.0% |", report)
        self.assertIn("| work | sampled_peak | pss | B | 2.00 MiB | 2.00–2.00 | 1/1 | +100.0% |", report)

    def test_insufficient_samples_are_not_a_peak(self):
        sample = {key: 100 for key in benchmark.METRICS}
        self.assertIsNone(benchmark.sampled_peak([sample, sample]))
        self.assertEqual(benchmark.sampled_peak([sample] * 3), sample)
        result = benchmark.summarize([
            {"sampled_peak": sample, "kernel_peak_rss": 200},
            {"sampled_peak": None, "kernel_peak_rss": 300},
        ])
        self.assertIsNone(result["sampled_peak"]["pss"]["median"])
        self.assertEqual(result["sampled_peak"]["pss"]["valid"], 1)
        self.assertEqual(result["kernel_peak"]["rss"]["median"], 250)

    @unittest.skipUnless(sys.platform == "linux", "requires Linux wait4")
    def test_short_process_keeps_kernel_peak_without_samples(self):
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "test.log"
            command = [sys.executable, "-c", "print('PASS : Fixture::work()')", "work"]
            with patch.object(benchmark, "read_memory", return_value=None):
                result = benchmark.measure(command, log, False, 0.02, 5, 0, 0.1)
            self.assertGreater(result["kernel_peak_rss"], 0)
            self.assertEqual(result["sample_count"], 0)
            self.assertIsNone(result["sampled_peak"])

    def test_binary_metadata_records_build_type_and_digest(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            executable = root / "fixture"
            executable.write_bytes(b"abc")
            (root / "CMakeCache.txt").write_text("CMAKE_BUILD_TYPE:STRING=Debug\n")
            data = benchmark.binary_metadata(executable, root)
            self.assertEqual(data["build_type"], "Debug")
            self.assertEqual(data["size_bytes"], 3)
            self.assertEqual(data["sha256"],
                             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
            self.assertEqual(benchmark.binary_metadata(executable)["build_type"], "unknown")

    @unittest.skipUnless(Path("/proc/self/smaps_rollup").exists(), "requires Linux procfs")
    def test_live_process_has_memory(self):
        sample = benchmark.read_memory(os.getpid())
        self.assertGreater(sample["rss"], 0)
        self.assertGreater(sample["pss"], 0)
        self.assertGreaterEqual(sample["rss"], sample["pss"])


if __name__ == "__main__":
    unittest.main()
