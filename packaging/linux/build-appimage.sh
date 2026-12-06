#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="$repo_root/build/appimage"
appdir="$build_dir/AppDir"
dist_dir="$repo_root/dist/linux"
linuxdeploy_command="${LINUXDEPLOY:-linuxdeploy}"
qt_plugin_command="${LINUXDEPLOY_QT_PLUGIN:-linuxdeploy-plugin-qt}"
appimagetool_command="${APPIMAGETOOL:-appimagetool}"

for tool in cmake "$linuxdeploy_command" "$qt_plugin_command" "$appimagetool_command"; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'Required AppImage build tool not found on PATH: %s\n' "$tool" >&2
        exit 1
    fi
done

case "$(uname -m)" in
    x86_64|aarch64)
        appimage_arch="$(uname -m)"
        ;;
    *)
        printf 'Unsupported AppImage architecture: %s\n' "$(uname -m)" >&2
        exit 1
        ;;
esac

cmake -S "$repo_root" -B "$build_dir" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$build_dir" --parallel

version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt" | head -n 1)"
if [[ -z "$version" ]]; then
    printf 'Could not determine project version from CMake cache\n' >&2
    exit 1
fi

qt_version_major=""
for major in 6 5; do
    if grep -q "^Qt${major}_DIR:" "$build_dir/CMakeCache.txt"; then
        qt_version_major="$major"
        break
    fi
done
if [[ -z "$qt_version_major" ]]; then
    printf 'Could not determine the selected Qt version from CMake cache\n' >&2
    exit 1
fi

qt_qmake=""
for candidate in "qmake${qt_version_major}" "qmake-qt${qt_version_major}" qmake; do
    candidate_path="$(command -v "$candidate" || true)"
    [[ -n "$candidate_path" ]] || continue
    candidate_version="$("$candidate_path" -query QT_VERSION 2>/dev/null || true)"
    if [[ "$candidate_version" == "${qt_version_major}."* ]]; then
        qt_qmake="$candidate_path"
        break
    fi
done
if [[ -z "$qt_qmake" ]]; then
    printf 'Could not find qmake for Qt %s selected by CMake\n' "$qt_version_major" >&2
    exit 1
fi

qt_plugins_source="$("$qt_qmake" -query QT_INSTALL_PLUGINS)"
if [[ ! -d "$qt_plugins_source" ]]; then
    printf 'Qt plugin directory does not exist: %s\n' "$qt_plugins_source" >&2
    exit 1
fi

qt_plugins_dir="$build_dir/qt-plugins"
rm -rf -- "$qt_plugins_dir"
mkdir -p "$qt_plugins_dir"
while IFS= read -r -d '' plugin_file; do
    relative_path="${plugin_file#"$qt_plugins_source"/}"
    if [[ "$relative_path" == "imageformats/kimg_jxr.so" ]]; then
        continue
    fi
    mkdir -p "$qt_plugins_dir/$(dirname "$relative_path")"
    ln -s "$plugin_file" "$qt_plugins_dir/$relative_path"
done < <(find "$qt_plugins_source" \( -type f -o -type l \) -print0)

rm -rf -- "$appdir"
install -Dm755 "$build_dir/attack-shark-x11" "$appdir/usr/bin/attack-shark-x11"
install -Dm644 "$repo_root/packaging/linux/attackshark-x11.desktop" \
    "$appdir/usr/share/applications/attackshark-x11.desktop"
install -Dm644 "$repo_root/packaging/linux/icons/attack-shark-x11.png" \
    "$appdir/usr/share/icons/hicolor/256x256/apps/attack-shark-x11.png"
install -Dm644 "$repo_root/LICENSE" \
    "$appdir/usr/share/licenses/attack-shark-x11/LICENSE"

NO_STRIP=1 APPIMAGE_EXTRACT_AND_RUN=1 "$linuxdeploy_command" \
    --appdir "$appdir" \
    --executable "$appdir/usr/bin/attack-shark-x11" \
    --desktop-file "$appdir/usr/share/applications/attackshark-x11.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/attack-shark-x11.png"

APPIMAGE_REAL_QMAKE="$qt_qmake" \
APPIMAGE_QT_PLUGIN_DIR="$qt_plugins_dir" \
QMAKE="$repo_root/packaging/linux/appimage-qmake-wrapper.sh" \
NO_STRIP=1 APPIMAGE_EXTRACT_AND_RUN=1 "$qt_plugin_command" \
    --appdir "$appdir"

mkdir -p "$dist_dir"
appimage_path="$dist_dir/attack-shark-x11-${version}-${appimage_arch}.AppImage"
ARCH="$appimage_arch" APPIMAGE_EXTRACT_AND_RUN=1 \
    "$appimagetool_command" "$appdir" "$appimage_path"
install -Dm644 "$repo_root/packaging/linux/70-attackshark.rules" \
    "$dist_dir/70-attackshark.rules"

printf 'Created %s\n' "$appimage_path"
