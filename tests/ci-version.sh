#!/usr/bin/env bash
set -euo pipefail
resolver="$PWD/scripts/ci-version.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git init -q -b master "$tmp/upstream"
cd "$tmp/upstream"
git config user.name Test
git config user.email test@example.invalid
git config uploadpack.allowFilter true
commit() { git commit -q --allow-empty -m "$(git branch --show-current)"; }
commit
git tag -a v3.2 -m release
for i in {1..5}; do commit; done
git tag v3.2.1
git switch -qc feature
commit
commit
feature=$(git rev-parse HEAD)
git switch -q master
commit
git tag v4.0-rc1
master=$(git rev-parse HEAD)
git merge -q --no-ff feature -m merge
git clone -q --depth 1 "file://$tmp/upstream" "$tmp/build"
cd "$tmp/build"
test "$(bash "$resolver")" = 3.2.7
# The runner's checkout can belong to another UID in a container.
export CI_REPOSITORY_URL="file://$tmp/upstream"
cd "$tmp"
test "$(MASTER_SHA=$master PR_HEAD_SHA=$feature bash "$resolver")" = 3.2.5
cd "$tmp/build"
test "$(git rev-parse --is-shallow-repository)" = true
git -C "$tmp/upstream" tag v3.3
test "$(bash "$resolver")" = 3.3
