"""Offline verification of stable and rolling-nightly Windows manifest contracts."""
import hashlib
import importlib.util
import tempfile
import unittest
from zipfile import ZipFile
from pathlib import Path

FILE = Path(__file__).resolve().parents[1] / "scripts" / "make-windows-update-manifest.py"
SPEC = importlib.util.spec_from_file_location("manifest", FILE)
MANIFEST = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MANIFEST)
SOURCE_SPEC = importlib.util.spec_from_file_location(
    "nightly_source", FILE.with_name("nightly-package-source.py"))
SOURCE = importlib.util.module_from_spec(SOURCE_SPEC)
SOURCE_SPEC.loader.exec_module(SOURCE)

ID1 = "nightly-20261016-120000-abc1234"
ID2 = "nightly-20261017-010000-abc5678"


class WindowsUpdateManifestTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.asset = Path(temp.name) / "matterleast-1.9-windows-x64-portable.zip"
        self.asset.write_bytes(b"sample zip bytes")

    def test_dmg_channels_and_architecture(self):
        for arch in ("arm64", "x86_64"):
            platform = "macos-" + arch
            for channel, identity, suffix in (("stable", "v1.9", ""), ("nightly", ID1, "-" + ID1)):
                dmg = self.asset.with_name(f"matterleast-1.9{suffix}-{platform}.dmg")
                dmg.write_bytes(b"sample disk image")
                doc = MANIFEST.make_manifest(channel, identity, dmg, platform=platform)
                self.assertEqual(doc["platform"], platform)
                self.assertEqual(doc["package"]["format"], "dmg")
                self.assertTrue(doc["package"]["url"].endswith("/" + dmg.name))
                self.assertNotIn("minimumLauncherProtocol", doc)
                with self.assertRaises(ValueError):
                    MANIFEST.make_manifest(channel, identity, dmg,
                        platform="macos-x86_64" if arch == "arm64" else "macos-arm64")

    def test_apk_channels_and_platform_isolation(self):
        for channel, identity, suffix in (("stable", "v1.9", ""), ("nightly", ID1, "-" + ID1)):
            apk = self.asset.with_name(f"matterleast-1.9{suffix}-android-arm64.apk")
            apk.write_bytes(b"sample apk")
            doc = MANIFEST.make_manifest(channel, identity, apk, platform="android-arm64")
            self.assertEqual(doc["platform"], "android-arm64")
            self.assertEqual(doc["package"]["format"], "apk")
            self.assertEqual(doc["package"]["sha256"], hashlib.sha256(apk.read_bytes()).hexdigest())
            self.assertNotIn("minimumLauncherProtocol", doc)
            self.assertEqual(doc.get("buildId"), ID1 if suffix else None)
            with self.assertRaises(ValueError):
                MANIFEST.make_manifest(channel, identity, apk)
            with self.assertRaises(ValueError):
                MANIFEST.validate_promotion(dict(doc, platform="windows-x64"), doc)
            with self.assertRaises(ValueError):
                MANIFEST.make_manifest(channel, ID2 if suffix else "v1.8", apk, platform="android-arm64")

    def nightly_asset(self, build_id=ID1):
        return self.asset.rename(self.asset.with_name(
            f"matterleast-1.9-{build_id}-windows-x64-portable.zip"))

    def test_reused_nightly_identity_comes_from_zip(self):
        sha = "abc1234" + "0" * 33
        def write_zip(identity):
            with ZipFile(self.asset, "w") as archive:
                archive.writestr("MatterLeast/MatterLeastLauncher.exe", "launcher")
                root = f"MatterLeast/versions/{identity}/MatterLeast/bin/"
                archive.writestr(root + "matterleast.exe", "runtime")
                archive.writestr(root + "MatterLeastUpdater.exe", "updater")

        write_zip(ID1)
        self.assertEqual(SOURCE.embedded_identity(self.asset, "1.9", sha), ID1)
        for version, source, expected in [("1.8", sha, ""), ("1.9", "f" * 40, ""),
                                          ("1.9", sha, ID2)]:
            with self.assertRaises(ValueError):
                SOURCE.embedded_identity(self.asset, version, source, expected)
        write_zip("v1.9")
        with self.assertRaises(ValueError):
            SOURCE.embedded_identity(self.asset, "1.9", sha)

    def test_reused_run_must_be_successful_and_merged(self):
        repo, sha, master, merged = "owner/repo", "a" * 40, "b" * 40, "c" * 40
        run = dict(path=".github/workflows/packages.yml", event="workflow_dispatch",
                   status="completed", conclusion="success", head_sha=sha,
                   repository={"full_name": repo}, head_repository={"full_name": repo})
        responses = {
            f"repos/{repo}/compare/{sha}...{master}": {"status": "diverged"},
            f"repos/{repo}/compare/{merged}...{master}": {"status": "ahead"},
            f"repos/{repo}/commits/{sha}/pulls": [
                {"merged_at": "2026-12-10", "merge_commit_sha": merged,
                 "base": {"ref": "master"}, "head": {"sha": sha}}],
            f"repos/{repo}/commits/{sha}": {"commit": {"tree": {"sha": "tree"}}},
            f"repos/{repo}/commits/{merged}": {"commit": {"tree": {"sha": "tree"}}},
        }
        self.assertEqual(SOURCE.validate_run(run, repo, master, responses.__getitem__), sha)
        for bad in (dict(run, conclusion="failure"), dict(run, event="pull_request"),
                    dict(run, head_repository={"full_name": "fork/repo"})):
            with self.assertRaises(ValueError):
                SOURCE.validate_run(bad, repo, master, responses.__getitem__)
        responses[f"repos/{repo}/commits/{merged}"]["commit"]["tree"]["sha"] = "different"
        with self.assertRaises(ValueError):
            SOURCE.validate_run(run, repo, master, responses.__getitem__)
        responses[f"repos/{repo}/commits/{sha}/pulls"][0]["merged_at"] = None
        with self.assertRaises(ValueError):
            SOURCE.validate_run(run, repo, master, responses.__getitem__)
        responses[f"repos/{repo}/compare/{sha}...{master}"]["status"] = "ahead"
        self.assertEqual(SOURCE.validate_run(run, repo, master, responses.__getitem__), sha)

    def test_stable_bytes_and_url(self):
        m = MANIFEST.make_manifest("stable", "v1.9", self.asset)
        self.assertEqual((m["version"], m["releaseTag"]), ("1.9", "v1.9"))
        self.assertNotIn("buildId", m)
        self.assertEqual(m["package"]["size"], self.asset.stat().st_size)
        self.assertEqual(m["package"]["sha256"], hashlib.sha256(b"sample zip bytes").hexdigest())
        self.assertEqual(m["package"]["url"], "https://github.com/Ri0n/matterleast/releases/download/v1.9/matterleast-1.9-windows-x64-portable.zip")

    def test_custom_package_url_requires_immutable_https_asset(self):
        url = f"https://updates.example.test/packages/{self.asset.name}"
        manifest = MANIFEST.make_manifest("stable", "v1.9", self.asset, url)
        self.assertEqual(manifest["package"]["url"], url)
        for bad in (url.replace("https:", "http:"), url.replace("updates.", "user@updates."),
                    url + "#fragment", url.replace(self.asset.name, "latest.zip"),
                    "https:///packages/" + self.asset.name, url.replace("updates.example.test", "host:bad"),
                    url.replace("updates.", "up dates.")):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                MANIFEST.make_manifest("stable", "v1.9", self.asset, bad)

    def test_nightly_uses_one_release_with_unique_asset(self):
        asset = self.nightly_asset()
        m = MANIFEST.make_manifest("nightly", ID1, asset)
        self.assertEqual(m["version"], "1.9")
        self.assertEqual(m["releaseTag"], "updates-nightly")
        self.assertEqual(m["buildId"], ID1)
        self.assertEqual(m["package"]["url"],
                         f"https://github.com/Ri0n/matterleast/releases/download/updates-nightly/{asset.name}")
        self.assertEqual(m["package"]["sha256"], hashlib.sha256(b"sample zip bytes").hexdigest())

    def test_reject_invalid_tags_and_mismatched_assets(self):
        for channel, identity in [
            ("stable", "v1.8"), ("stable", "v1.9/other"),
            ("nightly", "v1.9"), ("nightly", ID2), ("other", "v1.9"),
        ]:
            with self.subTest(channel=channel, identity=identity):
                with self.assertRaises(ValueError):
                    MANIFEST.make_manifest(channel, identity, self.asset)
        asset = self.nightly_asset()
        with self.assertRaises(ValueError):
            MANIFEST.make_manifest("nightly", ID2, asset)
        with self.assertRaises(ValueError):
            MANIFEST.make_manifest("stable", "v1.9", asset)

    def test_stable_rejects_rollback_and_allows_replay(self):
        old = MANIFEST.make_manifest("stable", "v1.9", self.asset)
        MANIFEST.validate_promotion(old, old)
        new = dict(old, version="1.8", releaseTag="v1.8")
        with self.assertRaises(ValueError):
            MANIFEST.validate_promotion(old, new)
        MANIFEST.validate_promotion(old, new, allow_rollback=True)

    def test_nightly_rejects_rollback_in_same_numeric_version(self):
        asset = self.nightly_asset()
        old = MANIFEST.make_manifest("nightly", ID1, asset)
        next_asset = asset.rename(asset.with_name(asset.name.replace(ID1, ID2)))
        new = MANIFEST.make_manifest("nightly", ID2, next_asset)
        MANIFEST.validate_promotion(old, new)
        MANIFEST.validate_promotion(new, new)
        with self.assertRaises(ValueError):
            MANIFEST.validate_promotion(new, old)
        MANIFEST.validate_promotion(new, old, allow_rollback=True)

    def test_migrate_legacy_nightly_pointer_safely(self):
        asset = self.nightly_asset(ID2)
        new = MANIFEST.make_manifest("nightly", ID2, asset)
        legacy = dict(new, releaseTag=ID1)
        del legacy["buildId"]
        MANIFEST.validate_promotion(legacy, new)
        stale = dict(new, releaseTag="updates-nightly", buildId=ID1)
        with self.assertRaises(ValueError):
            MANIFEST.validate_promotion(new, stale)
        with self.assertRaises(ValueError):
            MANIFEST.validate_promotion(dict(new, releaseTag="invalid"), new)

    def test_reject_invalid_asset_or_old_pointer(self):
        self.asset.write_bytes(b"")
        with self.assertRaises(ValueError):
            MANIFEST.make_manifest("stable", "v1.9", self.asset)
        self.asset.unlink()
        with self.assertRaises(ValueError):
            MANIFEST.make_manifest("stable", "v1.9", self.asset)
        self.asset.write_bytes(b"x")
        stable = MANIFEST.make_manifest("stable", "v1.9", self.asset)
        with self.assertRaises(ValueError):
            MANIFEST.validate_promotion(dict(stable, platform="linux-x64"), stable)


if __name__ == "__main__":
    unittest.main()
