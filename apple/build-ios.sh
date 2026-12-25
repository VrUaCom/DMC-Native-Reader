#!/usr/bin/env bash
# Builds DMC Native Reader for iOS from the same sources as the macOS app:
#   apple/build-ios.sh simulator   # "DMC Native Reader.app" for the iOS simulator
#   apple/build-ios.sh device      # an unsigned .ipa for an iPhone or iPad
#
# Needs Xcode and CMake. Nothing outside apple/.build-ios is written. The .ipa
# carries no signature: sign it with your own Apple identity (Xcode, AltStore,
# SideStore, Sideloadly) to put it on a device.
set -euo pipefail

kind="${1:-simulator}"
case "$kind" in
    simulator) sdk=iphonesimulator; suffix=-simulator; arch="${DMC_ARCH:-$(uname -m)}" ;;
    device) sdk=iphoneos; suffix=; arch=arm64 ;;
    *) echo "usage: build-ios.sh simulator|device" >&2; exit 2 ;;
esac
minimum=16.0
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
build="$here/.build-ios/$kind"
core="$build/core"
libs="$build/core-libs"
app="$build/DMC Native Reader.app"
sysroot="$(xcrun --sdk "$sdk" --show-sdk-path)"
jobs="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

echo "== C++ core ($sdk, $arch)"
cmake -S "$repo/app/src/main/cpp" -B "$core" \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_SYSROOT="$sysroot" \
    -DCMAKE_OSX_ARCHITECTURES="$arch" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$minimum" \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DDMC_NATIVE_READER_FFMPEG="${DMC_FFMPEG:-ON}" \
    -DDMC_NATIVE_READER_METAL=ON \
    -DDMC_NATIVE_READER_BUILD_TESTS=OFF >/dev/null
cmake --build "$core" --target dmc_reader_capi -j "$jobs"

rm -rf "$libs" && mkdir -p "$libs"
for lib in dmc_reader_capi dmc_native_reader_core dmc_native_reader_rengine_viewer \
           dmc_rengine_reader_core dmc_native_reader_stb_vorbis; do
    found="$(find "$core" -name "lib$lib.a" -print -quit)"
    [ -n "$found" ] || { echo "lib$lib.a was not built" >&2; exit 1; }
    cp "$found" "$libs/"
done
links=()
for lib in avformat avcodec avutil; do
    found="$(find "$core" -path "*ffmpeg-install/lib/lib$lib.a" -print -quit)"
    if [ -n "$found" ]; then cp "$found" "$libs/"; links+=("-l$lib"); fi
done

echo "== SwiftUI shell"
rm -rf "$app" && mkdir -p "$app"
xcrun --sdk "$sdk" swiftc -target "$arch-apple-ios$minimum$suffix" -swift-version 5 -O -whole-module-optimization \
    -parse-as-library -module-name DMCNativeReader -I "$here/Sources/CDMCReader" -L "$libs" \
    "$here"/Sources/DMCNativeReader/*.swift -lc++ ${links[@]+"${links[@]}"} \
    -framework Metal -framework QuartzCore -o "$app/DMCNativeReader"
cp "$here/Info-iOS.plist" "$app/Info.plist"
platform=iPhoneOS; [ "$kind" = simulator ] && platform=iPhoneSimulator
/usr/libexec/PlistBuddy -c "Add :CFBundleSupportedPlatforms array" -c "Add :CFBundleSupportedPlatforms:0 string $platform" \
    -c "Add :DTPlatformName string $sdk" "$app/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $(cat "$repo/packaging/VERSION")" \
    -c "Set :CFBundleVersion $(git -C "$repo" rev-list --count HEAD 2>/dev/null || echo 1)" "$app/Info.plist"
plutil -lint "$app/Info.plist"
"$repo/packaging/notices/collect.sh" "$app/Notices" "$core"
for icon in 60x60@2x:120 60x60@3x:180 76x76@2x~ipad:152 83.5x83.5@2x~ipad:167; do
    sips -z "${icon#*:}" "${icon#*:}" "$repo/packaging/icon-ios.png" --out "$app/AppIcon${icon%:*}.png" >/dev/null
done
for key in CFBundleIcons:AppIcon60x60 CFBundleIcons~ipad:AppIcon76x76; do
    /usr/libexec/PlistBuddy -c "Add :${key%:*}:CFBundlePrimaryIcon:CFBundleIconFiles:0 string ${key#*:}" "$app/Info.plist"
done
/usr/libexec/PlistBuddy -c "Add :CFBundleIcons~ipad:CFBundlePrimaryIcon:CFBundleIconFiles:1 string AppIcon83.5x83.5" "$app/Info.plist"

if [ "$kind" = simulator ]; then
    codesign --force --sign - "$app" >/dev/null
    echo "Built: $app"
else
    rm -rf "$build/Payload" "$build"/*.ipa && mkdir "$build/Payload"
    cp -R "$app" "$build/Payload/"
    (cd "$build" && zip -qry "DMC-Native-Reader-iOS-unsigned.ipa" Payload)
    echo "Built: $build/DMC-Native-Reader-iOS-unsigned.ipa"
fi
