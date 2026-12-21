#!/usr/bin/env bash
# 卸载 obs-hht-source
set -euo pipefail
NAME="obs-hht-source"
if [[ "${1:-}" == "--system" ]]; then
    rm -fv "/usr/lib/x86_64-linux-gnu/obs-plugins/$NAME.so"
    rm -rfv "/usr/share/obs/obs-plugins/$NAME"
else
    rm -rfv "${OBS_PLUGINS_DIR:-$HOME/.config/obs-studio/plugins}/$NAME"
fi
