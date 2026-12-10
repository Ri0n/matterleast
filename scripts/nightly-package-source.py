#!/usr/bin/env python3
"""Validate a reusable Packages run and recover its actual Windows build ID."""
import argparse
import json
import os
import re
import subprocess
from pathlib import Path
from zipfile import ZipFile

SHA = re.compile(r"[0-9a-f]{40}")
BUILD_ID = re.compile(r"nightly-\d{8}-\d{6}-([0-9a-f]{7,40})")
VERSION = re.compile(r"\d+\.\d+(?:\.\d+)?")


def gh_api(path):
    return json.loads(subprocess.check_output(["gh", "api", path], text=True))


def validate_run(run, repository, master_sha, api=gh_api):
    """Accept only successful same-repo manual Packages runs on merged code."""
    source = run.get("head_sha", "")
    if (run.get("path") != ".github/workflows/packages.yml"
            or run.get("event") != "workflow_dispatch"
            or run.get("status") != "completed"
            or run.get("conclusion") != "success"
            or (run.get("head_repository") or {}).get("full_name") != repository
            or (run.get("repository") or {}).get("full_name") != repository
            or not SHA.fullmatch(source) or not SHA.fullmatch(master_sha)):
        raise ValueError("Expected a successful manual Packages run from this repository")
    prefix = f"repos/{repository}/"

    def on_master(commit):
        return commit == master_sha or api(
            prefix + f"compare/{commit}...{master_sha}"
        ).get("status") in ("ahead", "identical")

    if on_master(source):
        return source

    # GitHub squash merges change the commit SHA. Require the exact final
    # PR head, a merged master target, and identical complete source trees.
    for pr in api(prefix + f"commits/{source}/pulls"):
        merged = pr.get("merge_commit_sha") or ""
        if (not pr.get("merged_at")
                or (pr.get("base") or {}).get("ref") != "master"
                or (pr.get("head") or {}).get("sha") != source
                or not SHA.fullmatch(merged) or not on_master(merged)):
            continue
        source_tree = api(prefix + f"commits/{source}")["commit"]["tree"]["sha"]
        merged_tree = api(prefix + f"commits/{merged}")["commit"]["tree"]["sha"]
        if source_tree == merged_tree:
            return source
    raise ValueError("Packages source is not on master or an identical squash-merged PR tree")


def embedded_identity(asset, version, source, expected=""):
    if not VERSION.fullmatch(version) or not SHA.fullmatch(source):
        raise ValueError("Invalid expected package version or source SHA")
    if asset.name != f"matterleast-{version}-windows-x64-portable.zip":
        raise ValueError("Unexpected Windows ZIP version")
    with ZipFile(asset) as archive:
        names = [item.filename for item in archive.infolist() if not item.is_dir()]
        if len(set(names)) != len(names):
            raise ValueError("Duplicate ZIP entries")
        if any(not name.startswith("MatterLeast/") or "\\" in name
               or ".." in name.split("/") for name in names):
            raise ValueError("Unexpected ZIP entry")
        identities = {name.split("/")[2] for name in names
                      if name.startswith("MatterLeast/versions/") and len(name.split("/")) > 3}
        if len(identities) != 1:
            raise ValueError("Expected exactly one versioned Windows runtime")
        build_id = identities.pop()
        match = BUILD_ID.fullmatch(build_id)
        if not match or not source.startswith(match.group(1)):
            raise ValueError("Windows runtime is not a nightly for the selected source SHA")
        if expected and build_id != expected:
            raise ValueError("Windows runtime buildId differs from the publishing identity")
        required = ("MatterLeast/MatterLeastLauncher.exe",
                    f"MatterLeast/versions/{build_id}/MatterLeast/bin/matterleast.exe",
                    f"MatterLeast/versions/{build_id}/MatterLeast/bin/MatterLeastUpdater.exe")
        for name in required:
            if name not in names or archive.getinfo(name).file_size == 0:
                raise ValueError(f"Missing or empty Windows runtime entry: {name}")
    return build_id


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run")
    run.add_argument("run_id")
    asset = commands.add_parser("asset")
    asset.add_argument("zip", type=Path)
    asset.add_argument("version")
    asset.add_argument("source")
    asset.add_argument("--expected", default="")
    args = parser.parse_args()
    if args.command == "run":
        if not re.fullmatch(r"[1-9][0-9]*", args.run_id):
            parser.error("run_id must be a numeric Actions run ID")
        if os.environ["GITHUB_REF"] != "refs/heads/master":
            parser.error("Reuse publication must be dispatched from master")
        repository = os.environ["GITHUB_REPOSITORY"]
        source = validate_run(gh_api(f"repos/{repository}/actions/runs/{args.run_id}"),
                              repository, os.environ["GITHUB_SHA"])
        print(f"source_sha={source}")
        print(f"run_id={args.run_id}")
    else:
        print("build_id=" + embedded_identity(args.zip, args.version, args.source, args.expected))


if __name__ == "__main__":
    main()
