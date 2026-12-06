#!/usr/bin/env bash
set -euo pipefail

: "${APPIMAGE_REAL_QMAKE:?APPIMAGE_REAL_QMAKE must point to the selected Qt qmake}"
: "${APPIMAGE_QT_PLUGIN_DIR:?APPIMAGE_QT_PLUGIN_DIR must point to the filtered plugin tree}"

if [[ "${1:-}" == "-query" ]]; then
    if [[ "${2:-}" == "QT_INSTALL_PLUGINS" ]]; then
        printf '%s\n' "$APPIMAGE_QT_PLUGIN_DIR"
        exit 0
    fi

    if [[ $# -eq 1 ]]; then
        "$APPIMAGE_REAL_QMAKE" -query | while IFS= read -r line; do
            if [[ "$line" == QT_INSTALL_PLUGINS:* ]]; then
                printf 'QT_INSTALL_PLUGINS:%s\n' "$APPIMAGE_QT_PLUGIN_DIR"
            else
                printf '%s\n' "$line"
            fi
        done
        exit
    fi
fi

exec "$APPIMAGE_REAL_QMAKE" "$@"
