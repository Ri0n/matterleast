import unittest
from unittest.mock import patch
import publish_ppa as p


def build(arch, state="Successfully built"):
    return {"arch_tag": arch, "buildstate": state}


class PublicationTests(unittest.TestCase):
    def test_pending_is_not_failure(self):
        source = {"status": "Pending", "source_package_version": "3.1-1"}
        self.assertFalse(p.ready(source, [build("amd64", "Currently building")], []))

    def test_all_packages_on_both_architectures(self):
        source = {"status": "Published", "source_package_version": "3.1-1"}
        builds = [build("amd64"), build("arm64")]
        binaries = [{"status": "Published", "binary_package_name": name,
                     "source_package_version": "3.1-1", "distro_arch_series_link": "/ubuntu/noble/" + arch}
                    for arch in p.ARCHES for name in p.PACKAGES]
        self.assertTrue(p.ready(source, builds, binaries))
        self.assertFalse(p.ready(source, builds[:1], binaries))
        binaries[-1]["status"] = "Pending"
        self.assertFalse(p.ready(source, builds, binaries))

    def test_failed_build(self):
        with self.assertRaisesRegex(RuntimeError, "Failed to build"):
            p.ready({"status": "Published"}, [build("amd64", "Failed to build")], [])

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
