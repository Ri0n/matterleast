"""Unit tests for the external Linux memory sampler."""
import importlib.util
import os
from pathlib import Path
import tempfile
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
            return {"sampled_peak": {key: n for key in benchmark.METRICS}}
        baseline = benchmark.summarize([run(1024), run(1024), run(9000)])
        candidate = benchmark.summarize([run(2048)])
        report = benchmark.report({"A": {"work": baseline}, "B": {"work": candidate}})
        self.assertIn("| work | sampled_peak | pss | A | 1.00 | +0.0% |", report)
        self.assertIn("| work | sampled_peak | pss | B | 2.00 | +100.0% |", report)

    @unittest.skipUnless(Path("/proc/self/smaps_rollup").exists(), "requires Linux procfs")
    def test_live_process_has_memory(self):
        sample = benchmark.read_memory(os.getpid())
        self.assertGreater(sample["rss"], 0)
        self.assertGreater(sample["pss"], 0)
        self.assertGreaterEqual(sample["rss"], sample["pss"])


if __name__ == "__main__":
    unittest.main()
