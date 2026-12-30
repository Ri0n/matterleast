import unittest
from unittest.mock import patch
import publish_ppa as p


def build(arch, state="Successfully built"):
    return {"arch_tag": arch, "buildstate": state}


class PublicationTests(unittest.TestCase):
    def test_directory_on_both_architectures_including_jammy(self):
        for series in p.SERIES:
            self.assertNotIn(p.AD_PACKAGE, p.required_packages(series, "3.6-2~ubuntu22.04.1"))
            version = "3.7-1~ubuntu" + p.SERIES[series] + ".1"
            source = {"status": "Published", "source_package_version": version}
            builds = [build(arch) for arch in p.ARCHES]
            binaries = [{"status": "Published", "binary_package_name": name,
                         "source_package_version": version,
                         "distro_arch_series_link": f"/ubuntu/{series}/{arch}"}
                        for arch in p.ARCHES for name in p.required_packages(series, version)]
            self.assertTrue(p.ready(series, source, builds, binaries))
            for arch in p.ARCHES:
                partial = [b for b in binaries if b["binary_package_name"] != p.AD_PACKAGE
                           or not b["distro_arch_series_link"].endswith("/" + arch)]
                self.assertFalse(p.ready(series, source, builds, partial))

    def test_pending_is_not_failure(self):
        source = {"status": "Pending", "source_package_version": "3.1-1"}
        self.assertFalse(p.ready("noble", source, [build("amd64", "Currently building")], []))

    def test_all_packages_on_both_architectures(self):
        source = {"status": "Published", "source_package_version": "3.2-2~ubuntu24.04.1"}
        builds = [build("amd64"), build("arm64")]
        binaries = [{"status": "Published", "binary_package_name": name,
                     "source_package_version": source["source_package_version"],
                     "distro_arch_series_link": "/ubuntu/noble/" + arch}
                    for arch in p.ARCHES for name in p.required_packages("noble", source["source_package_version"])]
        self.assertTrue(p.ready("noble", source, builds, binaries))
        self.assertFalse(p.ready("noble", source, builds[:1], binaries))
        without_calls = [b for b in binaries if b["binary_package_name"] != p.CALLS_PACKAGE]
        self.assertFalse(p.ready("noble", source, builds, without_calls))
        self.assertTrue(p.ready("jammy", source, builds, without_calls))
        for arch in p.ARCHES:
            one_missing = [b for b in binaries if b["binary_package_name"] != p.CALLS_PACKAGE
                           or not b["distro_arch_series_link"].endswith("/" + arch)]
            self.assertFalse(p.ready("noble", source, builds, one_missing))
        binaries[-1]["status"] = "Pending"
        self.assertFalse(p.ready("noble", source, builds, binaries))

    def test_calls_expected_only_on_supported_series_and_releases(self):
        for series in ("noble", "resolute", "stonking"):
            self.assertIn(p.CALLS_PACKAGE, p.required_packages(series, "3.1-1~ubuntu24.04.1"))
            self.assertNotIn(p.CALLS_PACKAGE, p.required_packages(series, "3.0-1~ubuntu24.04.1"))
        self.assertEqual(p.required_packages("jammy", "3.2-2~ubuntu22.04.1"), p.PACKAGES)

    def test_failed_build(self):
        with self.assertRaisesRegex(RuntimeError, "Failed to build"):
            p.ready("noble", {"status": "Published"}, [build("amd64", "Failed to build")], [])

    def test_missing_source(self):
        with patch("publish_ppa.sources", return_value=[]):
            self.assertIsNone(p.inspect("noble", "3.1"))

    def test_newer_accepted_version(self):
        records = [{"status": "Published", "source_package_version": "3.1-1"},
                   {"status": "Pending", "source_package_version": "3.2-1"},
                   {"status": "Deleted", "source_package_version": "3.3-1"}]
        self.assertEqual(p.active_source(records, "3.1")["source_package_version"], "3.2-1")


if __name__ == "__main__":
    unittest.main()
