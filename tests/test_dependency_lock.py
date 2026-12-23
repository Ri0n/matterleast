"""Dependency lock policy for QCA and QtKeychain.

No network access required; runnable with:
    python3 -m unittest discover -s tests -p test_dependency_lock.py -v
"""
import json
import re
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
        self.assertEqual(set(self.lock), {"qca", "qtkeychain", "android_openssl", "macos_openssl", "macos_qca_sdk"})
        for name in ("qca", "qtkeychain"):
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

    def test_system_qca_builds_do_not_require_openssl_headers(self):
        ci = (ROOT / ".github/workflows/build.yaml").read_text(encoding="utf-8")
        packages = (ROOT / ".github/workflows/packages.yml").read_text(encoding="utf-8")

        # Only the bundled QCA provider and signed Ed25519 plugin verification
        # compile against OpenSSL headers. System QCA2/3 loads its prebuilt
        # crypto provider dynamically.
        for job, following in (("ubuntu-2404", "ubuntu-2204"),
                               ("ubuntu-2204", "windows")):
            section = ci.split(f"  {job}:", 1)[1].split(f"  {following}:", 1)[0]
            self.assertNotIn("libssl-dev", section, job)
            self.assertIn("libqca-", section, job)

        ubuntu = packages.split("  debian:", 1)[1].split("  ubuntu_tui:", 1)[0]
        ubuntu_tui = packages.split("  ubuntu_tui:", 1)[1].split("  debian13:", 1)[0]
        debian = packages.split("  debian13:", 1)[1].split("  appimage:", 1)[0]
        debian_desktop, debian_tui = debian.split("- name: Package Debian 13 terminal client", 1)
        fedora = packages.split("  fedora:", 1)[1].split("  windows:", 1)[0]
        self.assertNotIn("libssl-dev", ubuntu)
        self.assertNotIn("libssl-dev", debian_desktop)
        self.assertNotIn("openssl-devel", fedora)
        self.assertIn("qca-qt6-ossl", fedora)
        self.assertIn("libqca-qt6-plugins", debian_desktop)
        for name, section in (("ubuntu_tui", ubuntu_tui), ("debian_tui", debian_tui)):
            with self.subTest(job=name):
                self.assertIn("libssl-dev", section)
                self.assertIn("-DMATTERLEAST_BUNDLED_QCA=ON", section)
                self.assertIn("-DMATTERLEAST_BUILD_TUI=ON", section)

        appimage = packages.split("  appimage:", 1)[1].split("  fedora:", 1)[0]
        self.assertIn("libssl-dev", appimage)
        signing = ci.split("  signed-plugins:", 1)[1]
        self.assertIn("libssl-dev openssl", signing)

    def test_ci_and_release_use_locked_qca(self):
        for path in (
            ROOT / ".github/workflows/build.yaml",
            ROOT / ".github/workflows/packages.yml",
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
        for package in ("qtkeychain-qt5-dev", "qtkeychain-qt6-dev",
                        "qtkeychain-qt6-devel"):
            self.assertIn(package, packages)
        linux_packages = packages.split("  windows:\n", 1)[0]
        package_jobs = dict(re.findall(r"^  ([\w-]+):\n(.*?)(?=^  [\w-]+:\n|\Z)", linux_packages, re.M | re.S))
        debian_desktop, debian_tui = package_jobs["debian13"].split("- name: Package Debian 13 terminal client", 1)
        for name, section in (("debian", package_jobs["debian"]),
                              ("debian13 desktop", debian_desktop),
                              ("debian13 TUI", debian_tui),
                              ("ubuntu_tui", package_jobs["ubuntu_tui"]),
                              ("appimage", package_jobs["appimage"]),
                              ("fedora", package_jobs["fedora"])):
            with self.subTest(job=name):
                self.assertIn("-DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON", section)
        for section in (debian_tui, package_jobs["ubuntu_tui"]):
            self.assertIn("-DMATTERLEAST_BUILD_TUI=ON", section)
        self.assertIn('dpkg-deb --contents "$deb"', packages)
        self.assertIn('rpm -qpl "$rpm_file"', packages)
        self.assertIn('find AppDir -iname', packages)
        # Check each consumer independently. Another job cannot mask a missing flag.
        jobs = dict(re.findall(r"^  ([\w-]+):\n(.*?)(?=^  [\w-]+:\n|\Z)", ci, re.M | re.S))
        for name in ("debian13", "ubuntu-2404", "ubuntu-2204", "headless-models", "terminal"):
            with self.subTest(job=name):
                self.assertIn("-DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON", jobs[name])
        self.assertIn("-DMATTERLEAST_USE_KEYCHAIN=ON", jobs["headless-models"])


if __name__ == "__main__":
    unittest.main()
