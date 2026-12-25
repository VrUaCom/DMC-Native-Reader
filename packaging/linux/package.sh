#!/usr/bin/env bash
# The Linux packages out of linux/.build/bin (linux/build-linux.sh):
#   dist/DMC-Native-Reader-Linux-v<version>-x86_64.{AppImage,deb,tar.gz}
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
version="$(cat "$repo/packaging/VERSION")"
bin="$repo/linux/.build/bin"
dist="$repo/dist"
name="DMC-Native-Reader-Linux-v$version-x86_64"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
rm -rf "$dist" && mkdir -p "$dist"

# What every package holds, under a prefix.
fill() {
    install -Dm755 -s "$bin/dmc_native_reader_linux" "$1/bin/dmc_native_reader_linux"
    install -Dm755 -s "$bin/dmc_native_reader_cli" "$1/bin/dmc_native_reader_cli"
    install -Dm644 "$repo/linux/dmc-native-reader.desktop" "$1/share/applications/dmc-native-reader.desktop"
    install -Dm644 "$repo/packaging/icon-512.png" "$1/share/icons/hicolor/512x512/apps/dmc-native-reader.png"
    install -Dm644 "$repo/linux/dmc-native-reader-mime.xml" "$1/share/mime/packages/dmc-native-reader-mime.xml"
    "$repo/packaging/notices/collect.sh" "$1/share/doc/dmc-native-reader" "$repo/linux/.build"
}

echo "== .deb"
deb="$work/deb"
fill "$deb/usr"
# The oldest C library the two programs run with.
glibc="$(objdump -T "$bin"/dmc_native_reader_* | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1 | sed 's/GLIBC_//')"
mkdir -p "$deb/DEBIAN"
cat > "$deb/DEBIAN/control" <<C
Package: dmc-native-reader
Version: $version
Architecture: amd64
Maintainer: VrUaCom <noreply@github.com>
Section: graphics
Priority: optional
Depends: libc6 (>= $glibc), libx11-6, libegl1, libgles2
Recommends: zenity | kdialog, pipewire-bin | pulseaudio-utils | alsa-utils
Installed-Size: $(du -sk "$deb/usr" | cut -f1)
Homepage: https://github.com/VrUaCom/DMC-Native-Reader
Description: Viewer of Devil May Cry 3 HD resources
 Models, stages, textures, motions, cutscenes, lights and effects from the
 files of your own copy of the game. Holds no game files.
C
for script in postinst postrm; do
    printf '#!/bin/sh\nset -e\ncommand -v update-mime-database >/dev/null && update-mime-database /usr/share/mime || true\ncommand -v update-desktop-database >/dev/null && update-desktop-database -q || true\n' > "$deb/DEBIAN/$script"
    chmod 755 "$deb/DEBIAN/$script"
done
dpkg-deb --root-owner-group --build "$deb" "$dist/$name.deb"

echo "== .tar.gz"
tree="$work/$name"
fill "$tree"
cat > "$tree/README.txt" <<T
DMC Native Reader $version for Linux x86_64

bin/dmc_native_reader_linux [file]   the viewer
bin/dmc_native_reader_cli            the command line tool

Needs glibc $glibc or newer, libX11, libEGL and libGLESv2; zenity or kdialog for
the file window. The programs run from any folder.
T
tar -C "$work" --owner=0 --group=0 -czf "$dist/$name.tar.gz" "$name"

echo "== .AppImage"
app="$work/AppDir"
fill "$app/usr"
cp "$repo/linux/dmc-native-reader.desktop" "$app/"
cp "$repo/packaging/icon-512.png" "$app/dmc-native-reader.png"
cp "$repo/packaging/icon-512.png" "$app/.DirIcon"
install -m755 "$repo/linux/AppRun" "$app/AppRun"
tool="${APPIMAGETOOL:-$repo/linux/.build/tools/appimagetool}"
if [ ! -x "$tool" ]; then
    mkdir -p "$(dirname "$tool")"
    curl -fsSL -o "$tool" https://github.com/AppImage/appimagetool/releases/download/1.9.0/appimagetool-x86_64.AppImage
    chmod +x "$tool"
fi
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$tool" --no-appstream "$app" "$dist/$name.AppImage"
chmod +x "$dist/$name.AppImage"
echo "glibc $glibc" | tee "$dist/requires.txt"
ls -la "$dist"
