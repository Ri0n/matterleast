"""Verify system QCA priority independently of Qt installations/network."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(shutil.which("cmake"), "cmake is required")
class SystemQcaSelectionTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="matterleast-qca-selection-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.prefix = self.root / "prefix"
        self.source = self.root / "source"
        self.source.mkdir()
        selection = (ROOT / "cmake" / "MatterLeastQcaSelection.cmake").as_posix()
        (self.source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.16)\n"
            "project(qca_selection LANGUAGES NONE)\n"
            "set(QT_VERSION_MAJOR 6)\n"
            "set(MATTERLEAST_QCA_LOCK_MIN_VERSION 3.0.10)\n"
            "set(MATTERLEAST_QCA_LOCK_TAG v3.5.2)\n"
            "set(MATTERLEAST_QCA_LOCK_COMMIT aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa)\n"
            "if(TEST_MACOS_SDK)\n  set(APPLE TRUE)\n  set(Qt6Core_VERSION 6.12.1)\nendif()\n"
            "if(TEST_WINDOWS_SDK)\n  set(WIN32 TRUE)\n  set(Qt6Core_VERSION 6.12.1)\nendif()\n"
            "if(TEST_ANDROID_SDK)\n  set(ANDROID TRUE)\n  set(Qt6Core_VERSION 6.12.1)\n"
            "  add_library(Qt6::Core STATIC IMPORTED)\nendif()\n"
            f'include("{selection}")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/static-provider.txt" "${MATTERLEAST_QCA_STATIC_PROVIDER_TARGET}")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/selection.txt" '
            '"${MATTERLEAST_QCA_PROVIDER}|${MATTERLEAST_QCA_TARGET}")\n'
        )

    def package(self, package_name, version, target):
        directory = self.prefix / "lib/cmake" / package_name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / f"{package_name}Config.cmake").write_text(
            f"add_library({target} INTERFACE IMPORTED)\n"
        )
        (directory / f"{package_name}ConfigVersion.cmake").write_text(
            f'set(PACKAGE_VERSION "{version}")\n'
            "if(PACKAGE_VERSION VERSION_LESS PACKAGE_FIND_VERSION)\n"
            "  set(PACKAGE_VERSION_COMPATIBLE FALSE)\n"
            "else()\n"
            "  set(PACKAGE_VERSION_COMPATIBLE TRUE)\n"
            "endif()\n"
            "if(PACKAGE_VERSION VERSION_EQUAL PACKAGE_FIND_VERSION)\n"
            "  set(PACKAGE_VERSION_EXACT TRUE)\n"
            "endif()\n"
        )

    def configure(self, *extra):
        build = self.root / ("build-" + str(len(list(self.root.glob("build-*")))))
        cmd = [
            "cmake", "-S", str(self.source), "-B", str(build),
            "-DCMAKE_PREFIX_PATH=" + str(self.prefix), *extra
        ]
        run = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
        return run, build

    def selected(self, *extra):
        run, build = self.configure(*extra)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return (build / "selection.txt").read_text()

    def test_qca3_preferred_when_both_installed(self):
        self.package("Qca3-qt6", "3.0.12", "Qca3::Qca")
        self.package("Qca-qt6", "2.3.10", "qca-qt6")
        self.assertEqual(self.selected(), "system-qca3|Qca3::Qca")

    def test_qca2_when_qca3_missing(self):
        self.package("Qca-qt6", "2.3.8", "qca-qt6")
        self.assertEqual(self.selected(), "system-qca2|qca-qt6")

    def test_outdated_qca3_falls_back_to_qca2(self):
        self.package("Qca3-qt6", "3.0.9", "Qca3::Qca")
        self.package("Qca-qt6", "2.3.10", "qca-qt6")
        self.assertEqual(self.selected(), "system-qca2|qca-qt6")

    def test_no_eligible_system_qca_means_bundled_fallback(self):
        self.package("Qca-qt6", "2.3.3", "qca-qt6")
        self.assertEqual(self.selected(), "|")

    def test_explicit_bundled_overrides_system(self):
        self.package("Qca3-qt6", "3.0.12", "Qca3::Qca")
        self.package("Qca-qt6", "2.3.10", "qca-qt6")
        self.assertEqual(self.selected("-DMATTERLEAST_BUNDLED_QCA=ON"), "|")

    def test_prebuilt_sdk_is_exact_and_does_not_fall_back(self):
        self.package("Qca3-qt6", "3.5.2", "Qca3::Qca")
        self.package("Qca-qt6", "2.3.10", "qca-qt6")
        sdk = self.root / "sdk"
        sdk.mkdir()
        (sdk / "QT-SDK-VERSION.txt").write_text("6.12.1\n")
        args = ("-DTEST_MACOS_SDK=ON", f"-DMATTERLEAST_QCA_SDK_ROOT={sdk}")
        # A suitable system package is not a substitute for a missing SDK.
        run, _ = self.configure(*args)
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        shutil.copytree(self.prefix / "lib", sdk / "lib")
        self.assertEqual(self.selected(*args), "prebuilt-qca3|Qca3::Qca")
        (sdk / "QT-SDK-VERSION.txt").write_text("6.11.2\n")
        run, _ = self.configure(*args)
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("does not match selected Qt", run.stdout + run.stderr)

    def test_windows_sdk_requires_exact_static_core_and_wincrypto(self):
        self.check_static_sdk("WINDOWS", "WinCrypto", "prebuilt-wincrypto-qca3")

    def test_android_sdk_requires_exact_static_core_and_android(self):
        self.check_static_sdk("ANDROID", "Android", "prebuilt-android-qca3")

    def check_static_sdk(self, platform, provider, selection):
        self.package("Qca3-qt6", "3.5.2", "Qca3::Qca")
        self.package("Qca-qt6", "2.3.10", "qca-qt6")
        sdk = self.root / "sdk"
        sdk.mkdir()
        (sdk / "QT-SDK-VERSION.txt").write_text("6.12.1\n")
        (sdk / "QCA-SDK-COMMIT.txt").write_text("a" * 40 + "\n")
        shutil.copytree(self.prefix / "lib", sdk / "lib")
        config = sdk / "lib/cmake/Qca3-qt6/Qca3-qt6Config.cmake"
        args = (f"-DTEST_{platform}_SDK=ON", "-DANDROID_ABI=arm64-v8a", "-DMATTERLEAST_BUNDLED_QCA=OFF",
                f"-DMATTERLEAST_QCA_SDK_ROOT={sdk}")
        static_targets = ("add_library(Qca3::Qca STATIC IMPORTED)\n"
                          f"add_library(Qca3::{provider} STATIC IMPORTED)\n")
        # Both archives must be available as static imported targets.
        config.write_text("add_library(Qca3::Qca STATIC IMPORTED)\n")
        run, _ = self.configure(*args)
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn(f"must export Qca3::{provider}", run.stdout + run.stderr)
        config.write_text(static_targets.replace(f"{provider} STATIC", f"{provider} SHARED"))
        run, _ = self.configure(*args)
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn(f"Expected a static QCA SDK target: Qca3::{provider}", run.stdout + run.stderr)
        config.write_text(static_targets)
        run, build = self.configure(*args)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual((build / "selection.txt").read_text(),
                         f"{selection}|Qca3::Qca")
        self.assertEqual((build / "static-provider.txt").read_text(), f"Qca3::{provider}")
        (sdk / "QCA-SDK-COMMIT.txt").write_text("b" * 40 + "\n")
        run, _ = self.configure(*args)
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("revision does not match", run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
