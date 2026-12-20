"""Test the fail-closed PE dependency walker without installing MinGW."""
import importlib.util
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

FILE = Path(__file__).resolve().parents[1] / "packaging/windows-cross/deploy-runtime.py"
SPEC = importlib.util.spec_from_file_location("deploy", FILE)
DEPLOY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(DEPLOY)


class CrossDeploymentTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.stage = self.root / "stage"
        self.qt = self.root / "qt"
        self.compiler_lib = self.root / "compiler"
        self.system = self.root / "system"
        self.touch(self.system / "libkernel32.a")
        self.touch(self.stage / "MatterLeastLauncher.exe", "KERNEL32.dll")
        self.touch(self.stage / "bin/matterleast.exe", "Qt6Widgets.dll\nQt6Multimedia.dll")
        self.touch(self.stage / "bin/MatterLeastUpdater.exe", "KERNEL32.dll")
        self.touch(self.qt / "bin/Qt6Widgets.dll", "Qt6Core.dll")
        self.touch(self.qt / "bin/Qt6Core.dll", "libstdc++-6.dll\nKERNEL32.dll")
        self.touch(self.qt / "bin/Qt6Multimedia.dll", "Qt6Core.dll")
        self.touch(self.compiler_lib / "libstdc++-6.dll", "api-ms-win-crt-runtime-l1-1-0.dll")
        for name in ("platforms/qwindows.dll", "sqldrivers/qsqlite.dll",
                     "tls/qschannelbackend.dll", "imageformats/qjpeg.dll",
                     "multimedia/windowsmediaplugin.dll"):
            self.touch(self.qt / "plugins" / name, "Qt6Core.dll")
        self.touch(self.qt / "plugins/tls/qopensslbackend.dll", "missing.dll")

    def touch(self, path, contents=""):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(contents)

    def fake_output(self, tool, *args):
        if tool == "compiler":
            name = args[0].split("=", 1)[1]
            path = (self.system if name == "libkernel32.a" else self.compiler_lib) / name
            return str(path) if path.is_file() else name
        return "file format pei-x86-64\n" + "\n".join(
            f"    DLL Name: {name}" for name in Path(args[-1]).read_text().splitlines())

    def run_deploy(self):
        with patch.object(DEPLOY, "output", self.fake_output):
            DEPLOY.deploy(self.stage, self.qt, "compiler", "objdump")

    def test_recursive_dependencies_and_dynamic_plugins(self):
        self.run_deploy()
        self.assertTrue((self.stage / "bin/Qt6Core.dll").is_file())
        self.assertTrue((self.stage / "bin/libstdc++-6.dll").is_file())
        self.assertTrue((self.stage / "plugins/multimedia/windowsmediaplugin.dll").is_file())
        self.assertFalse((self.stage / "plugins/tls/qopensslbackend.dll").exists())
        self.assertIn("Prefix=..", (self.stage / "bin/qt.conf").read_text())

    def test_missing_import_fails(self):
        self.touch(self.qt / "bin/Qt6Core.dll", "missing.dll")
        with self.assertRaisesRegex(ValueError, "Unresolved DLL missing.dll"):
            self.run_deploy()

    def test_launcher_cannot_depend_on_redistributables(self):
        self.touch(self.stage / "MatterLeastLauncher.exe", "libstdc++-6.dll")
        with self.assertRaisesRegex(ValueError, "Stable launcher depends"):
            self.run_deploy()

    def test_missing_platform_fails(self):
        (self.qt / "plugins/platforms/qwindows.dll").unlink()
        with self.assertRaisesRegex(ValueError, "Required Qt plugin missing"):
            self.run_deploy()


if __name__ == "__main__":
    unittest.main()
