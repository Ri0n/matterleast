#!/usr/bin/env bash
set -euo pipefail
[[ $# == 5 ]] || { echo "Usage: $0 TAG_OR_PR COMMIT SERIES REVISION OUTPUT" >&2; exit 2; }
tag=$1
commit=$2
series=$3
revision=$4
out=$(realpath -m "$5")
recipe=$(cd "$(dirname "$0")/debian" && pwd)
[[ -z "$commit" || "$commit" =~ ^[0-9a-f]{40}$ ]]
[[ "$revision" =~ ^[1-9][0-9]*$ ]]
case "$series" in
  jammy) suffix=ubuntu22.04.1; qt6=OFF; major=5
    qt_build='qtbase5-dev, libqt5svg5-dev, qtmultimedia5-dev, libqt5websockets5-dev, qtkeychain-qt5-dev, libqca-qt5-2-dev'
    qt_runtime='libqt5sql5-sqlite, libqt5svg5, libqt5multimedia5-plugins, gstreamer1.0-libav, libqca-qt5-2-plugins'
    qt_recommends='adwaita-qt, qt5-gtk-platformtheme, qtwayland5'; sdk=qtbase5-dev ;;
  noble|resolute|stonking) qt6=ON; major=6; sdk=qt6-base-dev
    qt_build='qt6-base-dev, qt6-svg-dev, qt6-multimedia-dev, qt6-websockets-dev, qtkeychain-qt6-dev, libqca-qt6-dev'
    qt_recommends='adwaita-qt6, qt6-gtk-platformtheme, qt6-wayland'
    qt_runtime='libqt6sql6-sqlite, libqt6svg6, libqca-qt6-plugins'
    case "$series" in
      noble) suffix=ubuntu24.04.1; qt_runtime+=', gstreamer1.0-plugins-base, gstreamer1.0-plugins-good, gstreamer1.0-libav' ;;
      resolute) suffix=ubuntu26.04.1; qt_runtime+=', qt6-svg-plugins' ;;
      stonking) suffix=ubuntu26.10.1; qt_runtime+=', qt6-svg-plugins' ;;
    esac ;;
  *) exit 2 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
test ! -e "$out/manifest.json"
if [[ "$tag" == pr ]]; then
  [[ "${GITHUB_EVENT_NAME:-}" == pull_request && -n "$commit" ]]
  actual=$(git rev-parse HEAD)
  [[ "$actual" == "$commit" ]]
  # The SDK package breaks pre-3.1 clients. Keep this CI version below v3.2.
  version=3.1.999
  orig="matterleast_${version}.orig.tar.gz"
  mkdir "$work/snapshot"
  git archive "$actual" | tar -xf - -C "$work/snapshot"
  printf '%s\n' "$version" > "$work/snapshot/.version"
  tar -C "$work/snapshot" --transform "s,^,matterleast-$version/," -czf "$work/$orig" .
  date=$(git show -s --format=%aD "$actual")
else
  [[ "$tag" =~ ^v[0-9]+\.[0-9]+(\.[0-9]+)?$ ]]
  version=${tag#v}
  orig="matterleast_${version}.orig.tar.gz"
  asset="matterleast-$version-source.tar.gz"
  repo=Ri0n/matterleast
  gh api "repos/$repo/releases/tags/$tag" > "$work/release.json"
  jq -e --arg tag "$tag" '.tag_name == $tag and .draft == false and .prerelease == false and .published_at != null' "$work/release.json" >/dev/null
  digest=$(jq -er --arg asset "$asset" '[.assets[] | select(.name == $asset)] | if length == 1 then .[0].digest else error("missing or duplicate asset") end' "$work/release.json")
  [[ "$digest" =~ ^sha256:[0-9a-f]{64}$ ]]
  actual=$(git ls-remote "https://github.com/$repo.git" "refs/tags/$tag" "refs/tags/$tag^{}" | tail -n1 | cut -f1)
  [[ "$actual" =~ ^[0-9a-f]{40}$ && ( -z "$commit" || "$commit" == "$actual" ) ]]
  gh release download "$tag" -R "$repo" -p "$asset" -D "$work"
  (cd "$work" && printf '%s  %s\n' "${digest#sha256:}" "$asset" | sha256sum -c -)
  mv "$work/$asset" "$work/$orig"
  date=$(date -Ru -d "$(jq -er .published_at "$work/release.json")")
fi
debversion="$version-$revision~$suffix"
tar -xzf "$work/$orig" -C "$work"
src="$work/matterleast-$version"
test -f "$src/CMakeLists.txt"
test "$(tr -d '[:space:]' < "$src/.version")" = "$version"
test ! -e "$src/debian"
# Qite is pinned in the released CMake file. No network access during build.
qite=$(sed -n 's/^[[:space:]]*GIT_TAG \([0-9a-f]\{40\}\)).*$/\1/p' "$src/CMakeLists.txt")
[[ "$qite" =~ ^[0-9a-f]{40}$ ]]
git init --quiet "$work/qite-checkout"
git -C "$work/qite-checkout" fetch --quiet --depth 1 https://github.com/Ri0n/qite.git "$qite"
test "$(git -C "$work/qite-checkout" rev-parse FETCH_HEAD)" = "$qite"
qite_orig="matterleast_${version}.orig-qite.tar.gz"
git -C "$work/qite-checkout" archive --format=tar --prefix=qite/ "$qite" | gzip -n > "$work/$qite_orig"
test ! -e "$src/qite"
tar -xzf "$work/$qite_orig" -C "$src"
# Screen sharing in newer releases uses PsiMedia's pinned capture sources.
# Bundle the same pristine component in every series, including Jammy, so
# the orig files of an upstream version never depend on its target series.
orig_files=("$work/$orig" "$work/$qite_orig")
licenses=(COPYING COPYING.LESSER qite/LICENSE)
calls_cmake="$src/plugins/calls-gstreamer/CMakeLists.txt"
capture_configure=''
screen_capture=''
if [[ -f "$calls_cmake" ]] && grep -q 'FetchContent_Declare(matterleast_screen_capture' "$calls_cmake"; then
  grep -qE '^[[:space:]]*GIT_REPOSITORY https://github\.com/psi-im/psimedia\.git[[:space:]]*$' "$calls_cmake"
  screen_capture=$(sed -n 's/^[[:space:]]*GIT_TAG \([0-9a-f]\{40\}\)[[:space:]]*$/\1/p' "$calls_cmake")
  [[ "$screen_capture" =~ ^[0-9a-f]{40}$ ]]
  git init --quiet "$work/psimedia-checkout"
  git -C "$work/psimedia-checkout" fetch --quiet --depth 1 https://github.com/psi-im/psimedia.git "$screen_capture"
  test "$(git -C "$work/psimedia-checkout" rev-parse FETCH_HEAD)" = "$screen_capture"
  psimedia_orig="matterleast_${version}.orig-psimedia.tar.gz"
  git -C "$work/psimedia-checkout" archive --format=tar --prefix=psimedia/ "$screen_capture" | gzip -n > "$work/$psimedia_orig"
  test ! -e "$src/psimedia"
  tar -xzf "$work/$psimedia_orig" -C "$src"
  orig_files+=("$work/$psimedia_orig")
  licenses+=(psimedia/COPYING)
fi
cp -a "$recipe" "$src/debian"
# Older release archives may lack one or both optional providers.
ad=OFF
ad_available=false
suggests=
if [[ -f "$src/plugins/ad-openldap/CMakeLists.txt" ]] && grep -q 'option(MATTERLEAST_BUILD_AD_OPENLDAP' "$src/CMakeLists.txt"; then
  ad=ON
  ad_available=true
  qt_build+=', libldap-dev (>= 2.5), libkrb5-dev, libsasl2-dev'
  suggests='Suggests: matterleast-ad-openldap'
else
  sed -i '/^Package: matterleast-ad-openldap$/,/^$/d' "$src/debian/control"
  rm "$src/debian/matterleast-ad-openldap.install"
fi
# Jammy ships GStreamer 1.20, below the minimum required for Calls.
calls=OFF
calls_available=false
if [[ "$series" != jammy && -f "$calls_cmake" ]] && grep -q 'option(MATTERLEAST_BUILD_CALLS_GSTREAMER' "$src/CMakeLists.txt"; then
  calls=ON
  calls_available=true
  qt_build+=', libgstreamer1.0-dev (>= 1.24), libgstreamer-plugins-base1.0-dev (>= 1.24), libgstreamer-plugins-bad1.0-dev (>= 1.24), libx11-dev, libxrandr-dev'
  if [[ -n "$suggests" ]]; then suggests+=', '; else suggests='Suggests: '; fi
  suggests+=matterleast-calls-gstreamer
  if [[ -n "$screen_capture" ]]; then
    capture_configure='-DFETCHCONTENT_SOURCE_DIR_MATTERLEAST_SCREEN_CAPTURE=$(CURDIR)/psimedia'
  fi
else
  sed -i '/^Package: matterleast-calls-gstreamer$/,$d' "$src/debian/control"
  rm "$src/debian/matterleast-calls-gstreamer.install"
fi
if [[ -n "$suggests" ]]; then
  sed -i "s/@PLUGIN_SUGGESTS@/$suggests/" "$src/debian/control"
else
  sed -i '/^@PLUGIN_SUGGESTS@$/d' "$src/debian/control"
fi
# The recipe is current, but the immutable published source may predate
# translation support. Match the source capability, not the recipe revision.
if [[ -f "$src/cmake/MatterLeastTranslations.cmake" ]]; then
  if [[ "$major" == 5 ]]; then qt_build+=', qttools5-dev'; else qt_build+=', qt6-tools-dev'; fi
else
  sed -i '\|^usr/share/locale/\*/LC_MESSAGES/matterleast\.qm$|d' "$src/debian/matterleast.install"
fi
sed -i -e "s/@QT_BUILD@/$qt_build/" -e "s/@QT_RUNTIME@/$qt_runtime/" -e "s/@QT_RECOMMENDS@/$qt_recommends/" -e "s/@QT_SDK@/$sdk/" "$src/debian/control"
sed -i -e "s/@QT6@/$qt6/" -e "s/@QT_MAJOR@/$major/" -e "s/@AD@/$ad/" -e "s/@CALLS@/$calls/" \
  -e "s|@CAPTURE_CONFIGURE@|$capture_configure|" "$src/debian/rules"
chmod +x "$src/debian/rules"
for license in "${licenses[@]}"; do
  printf '\n---- %s ----\n' "$license" >> "$src/debian/copyright"
  cat "$src/$license" >> "$src/debian/copyright"
done
cat > "$src/debian/changelog" <<EOF
matterleast ($debversion) $series; urgency=medium

  * Package MatterLeast $tag and its pinned source components.

 -- MatterLeast maintainers <rion4ik@gmail.com>  $date
EOF
(cd "$src" && dpkg-buildpackage -S -sa -us -uc -d)
cp "${orig_files[@]}" "$work/matterleast_${debversion}.dsc" \
   "$work/matterleast_${debversion}.debian.tar.xz" "$work/matterleast_${debversion}_source.changes" \
   "$work/matterleast_${debversion}_source.buildinfo" "$out/"
dpkg-source -x "$out/matterleast_${debversion}.dsc" "$work/extracted"
test -f "$work/extracted/qite/libqite/qite.cpp"
if [[ -n "$screen_capture" ]]; then
  test -f "$work/extracted/psimedia/gstprovider/gstscreencapturecontext.cpp"
fi
test "$(dpkg-parsechangelog -l "$work/extracted/debian/changelog" -S Version)" = "$debversion"
jq -n --arg tag "$tag" --arg commit "$actual" --arg series "$series" --arg version "$debversion" --arg qite "$qite" --arg screen_capture "$screen_capture" --argjson ad "$ad_available" --argjson calls "$calls_available" --arg changes "matterleast_${debversion}_source.changes" '{tag:$tag,commit:$commit,series:$series,version:$version,qite:$qite,screen_capture:$screen_capture,ad:$ad,calls:$calls,changes:$changes}' > "$out/manifest.json"
(cd "$out" && sha256sum *.tar.* *.dsc *.changes *.buildinfo manifest.json > SHA256SUMS.txt)
