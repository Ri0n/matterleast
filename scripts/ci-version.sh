#!/usr/bin/env bash
# Resolve a CI version without deepening the build checkout or fetching source files.
set -euo pipefail
source_sha=${PR_HEAD_SHA:-$(git -c safe.directory="$PWD" rev-parse HEAD)}
master=${MASTER_SHA:-refs/heads/master}
url=${CI_REPOSITORY_URL:-$(git remote get-url origin)}
history=$(mktemp -d)
trap 'rm -rf "$history"' EXIT
git init -q --bare "$history"
cd "$history"
git remote add origin "$url"
git fetch -q --no-tags --filter=tree:0 origin \
    "$master:refs/heads/mainline" "$source_sha:refs/heads/source" 'refs/tags/v*:refs/tags/v*'
base=$(git merge-base mainline source)
# Only first-parent commits on master advance the counter. Peel annotated tags.
git for-each-ref --format='%(refname:strip=2) %(objectname) %(*objectname)' refs/tags > tags.txt
git rev-list --first-parent "$base" | awk '
    FILENAME == "tags.txt" {
        if ($1 ~ /^v[0-9]+\.[0-9]+$/)
            release[($3 ? $3 : $2)] = substr($1, 2)
        next
    }
    !found && ($1 in release) {
        print release[$1] (FNR == 1 ? "" : "." (FNR - 1))
        found = 1
    }
    END {
        if (!found) {
            print "No vMAJOR.MINOR release on master before the branch point" > "/dev/stderr"
            exit 1
        }
    }
' tags.txt -
