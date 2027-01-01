#!/usr/bin/env bash

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
qt_root="${QT_ROOT:-/opt/local/libexec/qt6}"
qt_cmake="${QT_CMAKE:-$qt_root/bin/qt-cmake}"
macdeployqt="${MACDEPLOYQT:-$qt_root/bin/macdeployqt}"
build_dir="${BUILD_DIR:-$repo_root/build}"
dist_dir="${DIST_DIR:-$repo_root/dist/macos}"
deployment_target="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
binary="$build_dir/attack-shark-x11"
icon="$repo_root/packaging/macos/icons/attack-shark-x11.icns"
case "$(uname -m)" in
    x86_64|arm64)
        macos_arch="$(uname -m)"
        ;;
    *)
        printf 'Unsupported macOS architecture: %s\n' "$(uname -m)" >&2
        exit 1
        ;;
esac
app_path="$dist_dir/attack-shark-x11-${macos_arch}.app"
dmg_path="$dist_dir/attack-shark-x11-${macos_arch}.dmg"

for tool in "$qt_cmake" "$macdeployqt"; do
    if [[ ! -x "$tool" ]]; then
        printf 'Required Qt tool not found: %s\n' "$tool" >&2
        exit 1
    fi
done

"$qt_cmake" -S "$repo_root" -B "$build_dir" \
    -DCMAKE_PREFIX_PATH="$qt_root" \
    "-DCMAKE_OSX_DEPLOYMENT_TARGET=$deployment_target"
cmake --build "$build_dir" --parallel

if [[ ! -f "$binary" ]]; then
    printf 'macOS executable was not produced: %s\n' "$binary" >&2
    exit 1
fi

rm -rf "$app_path"
rm -f "$dmg_path"
mkdir -p "$app_path/Contents/MacOS" "$app_path/Contents/Resources"
cp "$binary" "$app_path/Contents/MacOS/attack-shark-x11"
cp "$icon" "$app_path/Contents/Resources/attack-shark-x11.icns"
chmod +x "$app_path/Contents/MacOS/attack-shark-x11"

cat > "$app_path/Contents/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>attack-shark-x11</string>
    <key>CFBundleIconFile</key>
    <string>attack-shark-x11.icns</string>
    <key>CFBundleIdentifier</key>
    <string>com.gabk9.attack-shark-x11</string>
    <key>CFBundleName</key>
    <string>Attack Shark X11</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0.2</string>
    <key>CFBundleVersion</key>
    <string>1.0.2</string>
    <key>LSMinimumSystemVersion</key>
    <string>13.0</string>
</dict>
</plist>
EOF

"$macdeployqt" "$app_path" -always-overwrite

hdiutil create \
    -volname "Attack Shark X11" \
    -srcfolder "$app_path" \
    -ov \
    -format UDZO \
    "$dmg_path"

if [[ ! -f "$dmg_path" ]]; then
    printf 'hdiutil did not produce the expected DMG: %s\n' \
        "$dmg_path" >&2
    exit 1
fi

printf 'macOS DMG written to %s\n' "$dmg_path"
