#!/usr/bin/env bash
# dist/DMC-Native-Reader-macOS-v<version>-<arch>.dmg out of the app that
# apple/build-mac.sh made: the app beside a link to Applications.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
version="$(cat "$repo/packaging/VERSION")"
arch="$(uname -m)"; [ "$arch" = arm64 ] && kind=Apple-silicon || kind=Intel
app="$here/.build/DMC Native Reader.app"
[ -d "$app" ] || { echo "Build the app first: apple/build-mac.sh" >&2; exit 1; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$repo/dist"
ditto "$app" "$work/DMC Native Reader.app"
ln -s /Applications "$work/Applications"
"$repo/packaging/notices/collect.sh" "$work/Notices" "$here/.build"
out="$repo/dist/DMC-Native-Reader-macOS-v$version-$kind.dmg"
rm -f "$out"
# hdiutil now and then finds its volume busy on a shared machine.
for try in 1 2 3; do
    hdiutil create -volname "DMC Native Reader $version" -srcfolder "$work" -fs HFS+ -format UDZO "$out" && break
    [ "$try" = 3 ] && exit 1
    sleep 5
done
echo "Built: $out"
