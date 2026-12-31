"""Keep the Windows Qt toolchain consistent across CI, packaging and upgrade smoke."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"


class WindowsQtToolchainTest(unittest.TestCase):
    def test_windows_qt_versions_agree(self):
        desktop = (WORKFLOWS / "desktop.yml").read_text(encoding="utf-8")
        for name in ("build.yaml", "packages.yml"):
            workflow = (WORKFLOWS / name).read_text(encoding="utf-8")
            self.assertIn("uses: ./.github/workflows/desktop.yml", workflow)
        smoke = (WORKFLOWS / "windows-upgrade-smoke.yml").read_text(encoding="utf-8")

        match = re.search(r'^  QT_WINDOWS_VERSION: "(\d+\.\d+\.\d+)"$',
                          desktop, re.MULTILINE)
        self.assertIsNotNone(match, "Windows release Qt version must be pinned")
        version = match.group(1)
        self.assertEqual(version, "6.12.0")
        self.assertIn(f"name: Windows 2025 — Qt {version}", desktop)
        self.assertIn("version: ${{ env.QT_WINDOWS_VERSION }}", desktop)
        self.assertIn("key: windows-msvc-qt${{ env.QT_WINDOWS_VERSION }}", desktop)
        self.assertIn(f"version: '{version}'", smoke)


if __name__ == "__main__":
    unittest.main()
