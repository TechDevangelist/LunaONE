#!/usr/bin/env bash

set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <amd64|arm64>" >&2
    exit 2
fi

arch="$1"
case "$arch" in
    amd64)
        linuxdeploy_arch=x86_64
        appimagetool_arch=x86_64
        ;;
    arm64)
        linuxdeploy_arch=aarch64
        appimagetool_arch=aarch64
        ;;
    *)
        echo "Unsupported architecture: $arch" >&2
        exit 2
        ;;
esac

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

version="$(sed -n 's/^project(LunaONE VERSION \([^ ]*\).*/\1/p' CMakeLists.txt)"
if [[ -z "$version" ]]; then
    echo "Could not read the LunaONE version from CMakeLists.txt" >&2
    exit 1
fi

build_dir="$root/build/linux"
appdir="$root/build/AppDir"
dist="$root/dist"

rm -rf "$appdir"
mkdir -p "$appdir/usr/bin" \
    "$appdir/usr/share/applications" \
    "$appdir/usr/share/icons/hicolor/256x256/apps" \
    "$dist"

cp "$build_dir/LunaONE" "$appdir/usr/bin/LunaONE"
if [[ -x "$build_dir/lunaone" ]]; then
    cp "$build_dir/lunaone" "$appdir/usr/bin/lunaone"
fi
if command -v convert >/dev/null 2>&1; then
    convert "$root/app/resources/LunaONEIcon.png" -resize 256x256 \
        "$appdir/usr/share/icons/hicolor/256x256/apps/lunaone.png"
else
    cp "$root/app/resources/LunaONEIcon.png" \
        "$appdir/usr/share/icons/hicolor/256x256/apps/lunaone.png"
fi

cat > "$appdir/usr/share/applications/lunaone.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=LunaONE
Comment=Amazon Luna native client
Exec=LunaONE
Icon=lunaone
Categories=Game;
Terminal=false
EOF

chmod +x "$appdir/usr/bin/LunaONE"
cp "$appdir/usr/share/applications/lunaone.desktop" "$appdir/lunaone.desktop"
cp "$appdir/usr/share/icons/hicolor/256x256/apps/lunaone.png" "$appdir/lunaone.png"

linuxdeploy="$root/.cache/linuxdeploy-${linuxdeploy_arch}.AppImage"
appimagetool="$root/.cache/appimagetool-${appimagetool_arch}.AppImage"
mkdir -p "$root/.cache"

curl -fL \
    "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-${linuxdeploy_arch}.AppImage" \
    -o "$linuxdeploy"
curl -fL \
    "https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-${appimagetool_arch}.AppImage" \
    -o "$appimagetool"
chmod +x "$linuxdeploy" "$appimagetool"

export APPIMAGE_EXTRACT_AND_RUN=1
"$linuxdeploy" \
    --appdir "$appdir" \
    --executable "$appdir/usr/bin/LunaONE" \
    --desktop-file "$appdir/usr/share/applications/lunaone.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/lunaone.png" \
    --icon-filename lunaone

output="$dist/LunaONE-V${version}-Linux-${arch}.AppImage"
"$appimagetool" "$appdir" "$output"
chmod +x "$output"

file "$output"
