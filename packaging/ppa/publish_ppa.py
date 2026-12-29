#!/usr/bin/env python3
"""Short Launchpad submission and read-only publication checks."""
import argparse
import json
import os
import re
import subprocess
import time
from pathlib import Path
from urllib.parse import urlencode, urlsplit
from urllib.request import urlopen

TARGET = "ppa:rion4ik/matterleast"
API = "https://api.launchpad.net/1.0"
URL = API + "/~rion4ik/+archive/ubuntu/matterleast"
SERIES = {"jammy": "22.04", "noble": "24.04", "resolute": "26.04", "stonking": "26.10"}
ARCHES = {"amd64", "arm64"}
PACKAGES = {"matterleast", "matterleast-dev"}
AD_PACKAGE = "matterleast-ad-openldap"
CALLS_PACKAGE = "matterleast-calls-gstreamer"
ACTIVE = {"Pending", "Published"}
BUILDING = {"Needs building", "Currently building", "Uploading build", "Gathering build output"}


def collection(url, **params):
    while url:
        parsed = urlsplit(url)
        if parsed.scheme != "https" or parsed.netloc != "api.launchpad.net":
            raise ValueError("Unexpected Launchpad API URL")
        if params:
            url += ("&" if parsed.query else "?") + urlencode(params)
        with urlopen(url, timeout=30) as response:
            page = json.load(response)
        yield from page["entries"]
        url, params = page.get("next_collection_link"), {}


def sources(series, version=None):
    params = {"ws.op": "getPublishedSources", "source_name": "matterleast",
              "exact_match": "true", "distro_series": API + "/ubuntu/" + series, "pocket": "Release"}
    if version:
        params["version"] = version
    return list(collection(URL, **params))


def compare(a, op, b):
    return subprocess.run(["dpkg", "--compare-versions", a, op, b], check=False).returncode == 0


def active_source(records, minimum):
    best = None
    for record in records:
        version = record["source_package_version"]
        if record["status"] in ACTIVE and compare(version, "ge", minimum):
            if best is None or compare(version, "gt", best["source_package_version"]):
                best = record
    return best


def required_packages(series, version):
    # Calls exists in the released v3.1 sources and requires GStreamer 1.24+.
    packages = PACKAGES.copy()
    if series != "jammy" and compare(version, "ge", "3.1~"):
        packages.add(CALLS_PACKAGE)
    # Linux AD landed after v3.6. Ignore Debian rebuild revisions.
    if compare(version.split("-", 1)[0], "gt", "3.6"):
        packages.add(AD_PACKAGE)
    return packages


def published_packages(source, binaries, arch):
    return {b["binary_package_name"] for b in binaries
            if b["status"] == "Published"
            and b["source_package_version"] == source["source_package_version"]
            and b["distro_arch_series_link"].rsplit("/", 1)[-1] == arch}


def ready(series, source, builds, binaries):
    for build in builds:
        state = build["buildstate"]
        if state not in BUILDING and state != "Successfully built":
            raise RuntimeError(f"{state}: {build.get('web_link', build.get('self_link'))}")
    if source["status"] != "Published" or not ARCHES <= {b["arch_tag"] for b in builds}:
        return False
    if any(b["buildstate"] != "Successfully built" for b in builds):
        return False
    expected = required_packages(series, source["source_package_version"])
    return all(expected <= published_packages(source, binaries, arch) for arch in ARCHES)


def inspect(series, minimum):
    source = active_source(sources(series), minimum)
    if not source:
        print(f"{series}: no accepted MatterLeast >= {minimum}", flush=True)
        return None
    builds = list(collection(source["self_link"], **{"ws.op": "getBuilds"}))
    binaries = list(collection(source["self_link"], **{"ws.op": "getPublishedBinaries"}))
    states = ", ".join(f"{b['arch_tag']}: {b['buildstate']}" for b in builds) or "no builds yet"
    published = ready(series, source, builds, binaries)
    expected = required_packages(series, source["source_package_version"])
    missing = [f"{arch}: {', '.join(sorted(expected - published_packages(source, binaries, arch)))}"
               for arch in sorted(ARCHES) if expected - published_packages(source, binaries, arch)]
    print(f"{series}: {source['source_package_version']}, {source['status']}; {states}; "
          f"{'all binaries published' if published else 'publication pending'}", flush=True)
    if missing:
        print(f"{series}: missing published binaries: {'; '.join(missing)}", flush=True)
    return published


def read_manifest(directory):
    data = json.loads((directory / "manifest.json").read_text())
    tag, series, version = data["tag"], data["series"], data["version"]
    if not re.fullmatch(r"v[0-9]+\.[0-9]+(?:\.[0-9]+)?", tag) or series not in SERIES:
        raise ValueError("Invalid release request")
    if not re.fullmatch(re.escape(tag[1:]) + r"-[1-9][0-9]*~ubuntu" + re.escape(SERIES[series]) + r"\.1", version):
        raise ValueError("Invalid Debian version")
    if data["changes"] != f"matterleast_{version}_source.changes" or not (directory / data["changes"]).is_file():
        raise ValueError("Invalid source changes file")
    for key in ("commit", "qite"):
        if not re.fullmatch(r"[0-9a-f]{40}", data[key]):
            raise ValueError("Invalid source commit")
    if data.get("screen_capture") and not re.fullmatch(r"[0-9a-f]{40}", data["screen_capture"]):
        raise ValueError("Invalid screen capture commit")
    return data


def upload(changes):
    dsc = changes.name.removesuffix("_source.changes") + ".dsc"
    for attempt in range(3):
        result = subprocess.run(["dput", TARGET, changes.name], cwd=changes.parent,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(result.stdout, flush=True)
        if result.returncode == 0:
            return
        transfers = re.findall(r"^[ \t]+Uploading ([^\s:]+): ([^\n]+)$", result.stdout, re.MULTILINE)
        if transfers != [(dsc, "550 Requested action not taken: internal server error")] or attempt == 2:
            raise RuntimeError("Ambiguous dput failure; inspect Launchpad before retrying")
        time.sleep(30 * (attempt + 1))


def submit(directory, fingerprint, gpg_command):
    data = read_manifest(directory)
    version, series = data["version"], data["series"]
    if inspect(series, version) is not None:
        print("Already accepted; no upload", flush=True)
        return
    if sources(series, version):
        raise RuntimeError("Version already used; choose a higher Debian revision")
    changes = directory / data["changes"]
    subprocess.run(["debsign", "-k" + fingerprint, "-p" + gpg_command, changes.name],
                   cwd=directory, check=True)
    stem = changes.name.removesuffix("_source.changes")
    for name in (stem + ".dsc", stem + "_source.buildinfo", changes.name):
        subprocess.run(["gpg", "--batch", "--verify", name], cwd=directory, check=True)
    upload(changes)
    print("Submitted; Launchpad acceptance and publication are asynchronous", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, nargs="?")
    parser.add_argument("--target", choices=[TARGET])
    parser.add_argument("--fingerprint")
    parser.add_argument("--gpg-command")
    parser.add_argument("--inspect", action="store_true")
    parser.add_argument("--series", choices=SERIES)
    parser.add_argument("--minimum", default="0")
    args = parser.parse_args()
    if args.inspect:
        errors = []
        for series in ([args.series] if args.series else SERIES):
            try:
                result = inspect(series, args.minimum)
                if args.series and os.environ.get("GITHUB_OUTPUT"):
                    with open(os.environ["GITHUB_OUTPUT"], "a") as output:
                        output.write(f"accepted={str(result is not None).lower()}\n")
            except RuntimeError as error:
                errors.append(f"{series}: {error}")
        if errors:
            raise RuntimeError("\n".join(errors))
    else:
        if not args.directory or not args.fingerprint or not args.gpg_command:
            parser.error("Submission requires a source directory and signing configuration")
        submit(args.directory, args.fingerprint, args.gpg_command)


if __name__ == "__main__":
    main()
