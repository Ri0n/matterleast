"""Dependency lock policy for QCA and QtKeychain.

No network access required; runnable with:
    python3 -m unittest discover -s tests -p test_dependency_lock.py -v
"""
import json
import re
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SEMVER = re.compile(r"v?(\d+)\.(\d+)\.(\d+)\Z")
SHA = re.compile(r"[0-9a-f]{40}\Z")


class DependencyLockContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lock = json.loads((ROOT / "dependencies.lock.json").read_text(encoding="utf-8"))

    def test_locked_dependencies_have_verified_version_shape(self):
        self.assertEqual(set(self.lock), {"qca", "android_static_qca", "qtkeychain", "android_openssl", "macos_openssl", "macos_qca_sdk"})
        for name in ("qca", "android_static_qca", "qtkeychain"):
            entry = self.lock[name]
            with self.subTest(name=name):
                self.assertEqual(set(entry), {"tag", "commit", "minimum_version"})
                self.assertRegex(entry["commit"], SHA)
                tag = SEMVER.fullmatch(entry["tag"])
                minimum = SEMVER.fullmatch(entry["minimum_version"])
                self.assertIsNotNone(tag)
                self.assertIsNotNone(minimum)
                self.assertGreaterEqual(
                    tuple(map(int, tag.groups())),
                    tuple(map(int, minimum.groups())),
                )

    def test_android_openssl_is_pinned(self):
        entry = self.lock["android_openssl"]
        self.assertEqual(set(entry), {"commit"})
        self.assertRegex(entry["commit"], SHA)
        workflow = (ROOT / ".github/workflows/android-debug.yml").read_text(encoding="utf-8")
        self.assertIn('["android_openssl"]["commit"]', workflow)
        self.assertNotIn(entry["commit"], workflow)

    def test_macos_openssl_bundle_is_pinned(self):
        entry = self.lock["macos_openssl"]
        self.assertEqual(set(entry), {"version", "revision", "sha256", "deployment_target"})
        self.assertRegex(entry["version"], SEMVER)
        self.assertRegex(entry["revision"], r"r[0-9]+\Z")
        self.assertRegex(entry["sha256"], r"[0-9a-f]{64}\Z")
        self.assertRegex(entry["deployment_target"], r"[0-9]+\.[0-9]+\Z")
        workflow = (ROOT / ".github/workflows/macos.yml").read_text(encoding="utf-8")
        self.assertIn('["macos_openssl"]', workflow)
        self.assertIn("--repo psi-im/qca", workflow)
        self.assertIn("shasum -a 256 -c", workflow)
        self.assertIn("scripts/macos_macho.py", workflow)
        self.assertNotIn("brew install openssl", workflow)
        self.assertNotIn(entry["version"], workflow)

    def test_macos_qca_sdk_archives_are_pinned(self):
        sdk = self.lock["macos_qca_sdk"]
        self.assertEqual(set(sdk), {"qt_version", "sha256"})
        self.assertRegex(sdk["qt_version"], SEMVER)
        self.assertEqual(set(sdk["sha256"]), {"arm64", "x86_64"})
        for digest in sdk["sha256"].values():
            self.assertRegex(digest, r"[0-9a-f]{64}\Z")
        workflow = (ROOT / ".github/workflows/macos.yml").read_text(encoding="utf-8")
        self.assertIn('["macos_qca_sdk"]', workflow)
        self.assertIn("qca3-qt6-macos-$ARCH.zip", workflow)
        self.assertIn("MATTERLEAST_QCA_SDK_ROOT", workflow)
        self.assertNotIn("OPENSSL_USE_STATIC_LIBS=TRUE", workflow)

    def test_cmake_uses_lock_instead_of_different_hardcoded_revision(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("include(cmake/MatterLeastDependencyLock.cmake)", cmake)
        self.assertIn("matterleast_load_dependency(qca MATTERLEAST_QCA_LOCK)", cmake)
        self.assertIn("matterleast_load_dependency(android_static_qca MATTERLEAST_QCA_LOCK)", cmake)
        self.assertNotIn("matterleast_load_dependency(qca_windows", cmake)
        self.assertIn('set(QCA_VERSION "${MATTERLEAST_QCA_LOCK_TAG}"', cmake)
        self.assertIn("matterleast_load_dependency(qtkeychain MATTERLEAST_QTKEYCHAIN_LOCK)", cmake)
        self.assertIn("tar.gz/\u0024{MATTERLEAST_QCA_LOCK_COMMIT}", cmake)
        self.assertIn("tar.gz/\u0024{MATTERLEAST_QTKEYCHAIN_LOCK_COMMIT}", cmake)
        selection = (ROOT / "cmake/MatterLeastQcaSelection.cmake").read_text(encoding="utf-8")
        self.assertIn("include(cmake/MatterLeastQcaSelection.cmake)", cmake)
        self.assertIn("\u0024{MATTERLEAST_QCA_LOCK_MIN_VERSION} CONFIG QUIET", selection)
        self.assertIn("Qca-qt\u0024{QT_VERSION_MAJOR}", selection)
        for name, entry in self.lock.items():
            if "commit" in entry:
                self.assertNotIn(entry["commit"], cmake, name)

    def test_bundled_qca_is_fully_static(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        crypto = (ROOT / "sources/crypto/CryptoInitializer.cpp").read_text(encoding="utf-8")
        tests = (ROOT / "tests/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("set(BUILD_SHARED_LIBS OFF CACHE BOOL", cmake)
        self.assertIn("set(LOAD_SHARED_PLUGINS OFF CACHE BOOL", cmake)
        self.assertIn('set(_matterleast_qca_plugin "ossl")', cmake)
        self.assertIn('set(_matterleast_qca_plugin "wincrypto")', cmake)
        self.assertIn('set(BUILD_PLUGINS "${_matterleast_qca_plugin}"', cmake)
        self.assertIn('set(WITH_${_qca_candidate}_PLUGIN "${_qca_enabled}"', cmake)
        for provider in ("botan", "cyrus-sasl", "gcrypt", "gnupg",
                         "logger", "nss", "pkcs11", "softstore"):
            self.assertIn(provider, cmake)
        self.assertIn("foreach(_matterleast_qca_provider IN LISTS PLUGINS)", cmake)
        self.assertIn("Unexpected bundled QCA provider", cmake)
        self.assertIn('set(DEVELOPER_MODE ON CACHE BOOL', cmake)
        self.assertIn('"STATIC_LIBRARY"', cmake)
        self.assertIn("set(MATTERLEAST_QCA_STATIC_PROVIDER_TARGET qca-${_matterleast_qca_plugin})", cmake)
        self.assertIn("target_link_libraries(matterleast-crypto PUBLIC ${MATTERLEAST_QCA_STATIC_PROVIDER_TARGET})", cmake)
        selection = (ROOT / "cmake/MatterLeastQcaSelection.cmake").read_text(encoding="utf-8")
        self.assertIn("set(MATTERLEAST_QCA_STATIC_PROVIDER_TARGET Qca3::WinCrypto)", selection)
        self.assertIn("QCA_STATIC MATTERLEAST_STATIC_QCA_OSSL", cmake)
        self.assertIn("QCA_STATIC MATTERLEAST_STATIC_QCA_WINCRYPTO", cmake)
        self.assertIn("Q_IMPORT_PLUGIN(qca_ossl)", crypto)
        self.assertIn("Q_IMPORT_PLUGIN(qca_wincrypto)", crypto)
        for consumer in ("backend/LocalMessageCrypto.cpp", "crypto/RsaSha256Verifier.cpp"):
            self.assertIn("initializeCrypto();", (ROOT / "sources" / consumer).read_text(encoding="utf-8"))
        self.assertIn("matterleast-crypto", tests)
        self.assertNotIn("matterleast-stage-qca-runtime", cmake)

    @unittest.skipUnless(shutil.which("bash"), "bash is required")
    def test_desktop_deb_dependencies(self):
        # Exercise the real branches without running a package manager or CMake.
        probe = r"""
            PATH=/nonexistent
            sudo() { "$@"; }
            apt-get() { printf '%s\n' "$@"; }
            qmake6() { echo 6.8.2; }
            cmake() { printf '%s\n' "$@"; }
            source "$0"
        """
        script = ROOT / ".github/scripts/configure-deb.sh"
        for target in ("ubuntu-22.04", "ubuntu-24.04", "ubuntu-26.04", "ubuntu-26.10", "debian-13"):
            for mode in ("ci", "package"):
                if mode == "ci" and target in ("ubuntu-26.04", "ubuntu-26.10"):
                    continue
                with self.subTest(target=target, mode=mode):
                    args = subprocess.check_output(["bash", "-c", probe, str(script), target, mode],
                                                   text=True).splitlines()
                    bundled = target == "debian-13" and mode == "ci"
                    qt = 5 if target == "ubuntu-22.04" else 6
                    self.assertIn(f"-DQT_6={'ON' if qt == 6 else 'OFF'}", args)
                    self.assertIn("openssl", args)
                    self.assertEqual("libssl-dev" in args, bundled)
                    self.assertEqual("-DMATTERLEAST_BUNDLED_QCA=ON" in args, bundled)
                    provider = "libqca-qt5-2-plugins" if qt == 5 else "libqca-qt6-plugins"
                    self.assertEqual(provider in args, not bundled)
                    self.assertIn(f"qtkeychain-qt{qt}-dev", args)
                    self.assertIn("-DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON", args)
                    self.assertEqual("-DMATTERLEAST_ENABLE_AI=ON" in args, mode == "ci" and target.startswith("ubuntu-"))
                    self.assertEqual("-DMATTERLEAST_BUILD_AD_OPENLDAP=ON" in args,
                                     mode == "package" or target != "ubuntu-24.04")
                    calls = mode == "package" and qt == 6
                    self.assertEqual("-DMATTERLEAST_BUILD_CALLS_GSTREAMER=ON" in args, calls)
                    self.assertEqual("libgstreamer-plugins-bad1.0-dev" in args, calls)

    def test_other_linux_qca_providers(self):
        ci = (ROOT / ".github/workflows/build.yaml").read_text(encoding="utf-8")
        packages = (ROOT / ".github/workflows/packages.yml").read_text(encoding="utf-8")
        appimage, fedora = packages.split("  appimage:", 1)[1].split("  fedora:", 1)
        self.assertNotIn("openssl-devel", fedora)
        self.assertIn("qca-qt6-ossl", fedora)
        self.assertIn("libssl-dev", appimage)
        self.assertIn("libssl-dev openssl", ci.split("  signed-plugins:", 1)[1])

    def test_ci_and_release_use_locked_qca(self):
        for path in (
            ROOT / ".github/workflows/build.yaml",
            ROOT / ".github/workflows/packages.yml",
            ROOT / ".github/workflows/desktop.yml",
        ):
            with self.subTest(workflow=path.name):
                workflow = path.read_text(encoding="utf-8")
                self.assertIn("-DMATTERLEAST_BUNDLED_QCA=ON", workflow)
                self.assertNotIn(self.lock["qca"]["commit"], workflow)
                self.assertNotIn(self.lock["qca"]["tag"], workflow)
                # Linux packaging still needs OpenSSL for the ossl provider;
                # native Windows packaging must not bundle any OpenSSL DLLs.
                if path.name == "packages.yml":
                    self.assertIn("libssl-dev", workflow)
                self.assertIn("wincrypto", (ROOT / "CMakeLists.txt").read_text())

    def test_linux_packages_require_system_qtkeychain(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        packages = (ROOT / ".github/workflows/packages.yml").read_text(encoding="utf-8")
        ci = (ROOT / ".github/workflows/build.yaml").read_text(encoding="utf-8")
        self.assertIn("option(MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN", cmake)
        self.assertIn("if(NOT _matterleast_system_keychain_target)", cmake)
        self.assertIn("Bundled fallback is prohibited.", cmake)
        self.assertIn('", libqt6keychain1"', cmake)
        self.assertIn('", libqt5keychain1"', cmake)
        self.assertIn('", qtkeychain-qt6"', cmake)
        desktop = (ROOT / ".github/workflows/desktop.yml").read_text(encoding="utf-8")
        self.assertIn('bash .github/scripts/configure-deb.sh "$TARGET" "$MODE"', desktop)
        self.assertIn('dpkg-deb --contents "$deb"', desktop)
        self.assertIn("qtkeychain-qt6-devel", packages)
        self.assertIn('rpm -qpl "$rpm_file"', packages)
        self.assertIn('find AppDir -iname', packages)
        appimage, fedora = packages.split("  appimage:", 1)[1].split("  fedora:", 1)
        headless, terminal = ci.split("  headless-models:", 1)[1].split("  terminal:", 1)
        self.assertIn("-DMATTERLEAST_USE_KEYCHAIN=ON", headless)
        for job in (appimage, fedora, headless):
            self.assertIn("-DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON", job)

        # The TUI always builds bundled QCA, even alongside a system-QCA desktop.
        tui = (ROOT / ".github/scripts/tui.sh").read_text(encoding="utf-8")
        for flag in ("libssl-dev", "qtkeychain-qt6-dev", "-DMATTERLEAST_BUNDLED_QCA=ON",
                     "-DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON", "-DMATTERLEAST_BUILD_TUI=ON"):
            self.assertIn(flag, tui)
        self.assertIn("install_tui_dependencies ", terminal)
        self.assertIn("configure_tui ", terminal)
        self.assertIn("build_tui_deb ", desktop)
        self.assertIn("build_tui_deb ", packages.split("  ubuntu_tui:", 1)[1])


if __name__ == "__main__":
    unittest.main()
