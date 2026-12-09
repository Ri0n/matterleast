#!/usr/bin/env bash
# Resolve once per Windows package job; the publishing caller owns its buildId.
set -euo pipefail

install_id="${PACKAGE_INSTALL_ID:-}"
channel="${PACKAGE_UPDATE_CHANNEL:-stable}"
if [[ "$channel" == nightly && -z "$install_id" ]]; then
    if [[ "${GITHUB_EVENT_NAME:-}" != workflow_dispatch ||
          "${GITHUB_WORKFLOW_REF:-}" != "${GITHUB_REPOSITORY}/.github/workflows/packages.yml@"* ]]; then
        echo "::error::Nightly publishing caller must supply install_id"
        exit 1
    fi
    install_id="nightly-$(date -u +%Y%m%d-%H%M%S)-${GITHUB_SHA:0:12}"
fi

# Keep CMake's identity/channel checks authoritative; reject unsafe workflow
# output before handing it to subsequent steps.
if [[ -n "$install_id" && ! "$install_id" =~ ^[a-zA-Z0-9.-]+$ ]]; then
    echo "::error::Invalid package install_id"
    exit 1
fi
printf 'install_id=%s\n' "$install_id" >> "$GITHUB_OUTPUT"
