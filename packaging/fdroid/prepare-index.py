#!/usr/bin/env python3
"""Build and verify a signed F-Droid index without staging APKs or keys for deployment."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from fdroidserver import common, index

HERE = Path(__file__).resolve().parent
APP_ID = "io.github.ri0n.matterleast"


def sha256(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def prepare(apk, repo_url, output):
    match = re.fullmatch(r"matterleast-([0-9]+)\.([0-9]+)-android-arm64\.apk", apk.name)
    if not match:
        raise ValueError("Expected a versioned stable release APK")
    major, minor = map(int, match.groups())
    version = ".".join(match.groups())

    # The generated config and signing key exist only in a private temporary
    # directory. The APK is scanned as-is and removed before staging assets.
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix="matterleast-fdroid-") as directory:
        work = Path(directory)
        repo = work / "repo"
        repo.mkdir()
        shutil.copyfile(apk, repo / apk.name)
        shutil.copytree(HERE / "metadata", work / "metadata")
        shutil.copyfile(HERE.parent.parent / "resources/msix/StoreLogo.png", work / "icon.png")
        app_icon = work / "metadata" / APP_ID / "en-US" / "icon.png"
        app_icon.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(work / "icon.png", app_icon)
        keystore = work / "repo.jks"
        keystore.write_bytes(base64.b64decode(os.environ["FDROID_KEYSTORE_BASE64"], validate=True))
        config = {
            "repo_url": repo_url,
            "repo_name": "MatterLeast",
            "repo_description": "Official stable MatterLeast releases for Android.",
            "repo_icon": "icon.png",
            "archive_older": 0,
            "keystore": str(keystore),
            "repo_keyalias": "fdroid",
            "keystorepass": {"env": "FDROID_KEYSTORE_PASSWORD"},
            "keypass": {"env": "FDROID_KEY_PASSWORD"},
        }
        (work / "config.yml").write_text(json.dumps(config), encoding="utf-8")
        certificate = subprocess.check_output([
            "keytool", "-exportcert", "-alias", "fdroid", "-keystore", str(keystore),
            "-storepass:env", "FDROID_KEYSTORE_PASSWORD",
        ])
        fingerprint = hashlib.sha256(certificate).hexdigest().upper()

        subprocess.run(["fdroid", "update"], cwd=work, check=True)
        # Verify that fdroidserver actually included the expected signed APK
        # (it can skip APKs with bad signatures or missing metadata).
        os.chdir(work)
        common.read_config()
        entry, _, _ = index.get_index_from_jar(str(repo / "entry.jar"), fingerprint)
        if entry["index"]["sha256"] != sha256(repo / "index-v2.json"):
            raise ValueError("Signed entry does not match the generated index")
        packages = json.loads((repo / "index-v2.json").read_text())["packages"]
        if set(packages) != {APP_ID} or len(packages[APP_ID]["versions"]) != 1:
            raise ValueError("Expected exactly one MatterLeast release in the index")
        if not packages[APP_ID]["metadata"].get("icon"):
            raise ValueError("Missing application icon in the index")
        release = next(iter(packages[APP_ID]["versions"].values()))
        file = release["file"]
        manifest = release["manifest"]
        # Both the original and the replacement can be live during the 3.7 rollout.
        codes = {major * 1000000 + minor * 1000}
        if version == "3.7":
            codes.add(3007001)
        if (file["name"] != "/" + apk.name or file["sha256"] != sha256(apk)
                or file["size"] != apk.stat().st_size or manifest["versionName"] != version
                or manifest["versionCode"] not in codes):
            raise ValueError("Indexed APK does not match the versioned GitHub release")
        (repo / apk.name).unlink()
        if list(repo.rglob("*.apk")):
            raise ValueError("APK must not be uploaded to Workers Static Assets")
        shutil.rmtree(repo / "status", ignore_errors=True)
        shutil.copytree(repo, output / "fdroid" / "repo")
        print(f"Repository: {repo_url}?fingerprint={fingerprint}")
        if os.environ.get("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as outputs:
                outputs.write(f"fingerprint={fingerprint}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("repo_url")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    prepare(args.apk.resolve(), args.repo_url, args.output.resolve())
