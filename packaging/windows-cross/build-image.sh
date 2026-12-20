#!/usr/bin/env bash
# Give Docker only the SDK recipe and dependency pins, not the app checkout.
set -euo pipefail
[[ $# == 2 ]] || { echo "Usage: $0 BASE_IMAGE SDK_IMAGE" >&2; exit 2; }
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
source_dir=$(cd "$here/../.." && pwd)
context=$(mktemp -d)
trap 'rm -rf "$context"' EXIT
python3 "$here/dependency-pins.py" "$source_dir" > "$context/pins.json"
cp "$here"/{Dockerfile,prepare-dependencies.sh,build-dependencies.sh,build.sh,dependency-pins.py} "$context/"
docker build --pull=false --build-arg "BASE_IMAGE=$1" -t "$2" "$context"
