#!/usr/bin/env bash
# Seewo Whiteboard Player · OBS Edition  —  Linux x86_64 安装脚本
# 用法:
#   ./install.sh            装到当前用户 (~/.config/obs-studio/plugins)
#   sudo ./install.sh --system   装到系统 (/usr/lib/x86_64-linux-gnu/obs-plugins)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NAME="obs-hht-source"

if [[ "${1:-}" == "--system" ]]; then
    BIN_DIR="/usr/lib/x86_64-linux-gnu/obs-plugins"
    DATA_DIR="/usr/share/obs/obs-plugins/$NAME"
    ROOT_PLUGIN="/usr/lib/x86_64-linux-gnu/obs-plugins/$NAME"
    if [[ $EUID -ne 0 ]]; then echo "需要 root：sudo ./install.sh --system"; exit 1; fi
    mkdir -p "$BIN_DIR" "$DATA_DIR"
    cp "$HERE/$NAME/obs-hht-source.so" "$BIN_DIR/$NAME.so"
    cp "$HERE/$NAME/data/"*.png "$DATA_DIR/"
    echo "已装到系统目录:"
    echo "  $BIN_DIR/$NAME.so"
    echo "  $DATA_DIR/"
else
    DEST="${OBS_PLUGINS_DIR:-$HOME/.config/obs-studio/plugins}"
    P="$DEST/$NAME"
    mkdir -p "$P/bin/64bit" "$P/data/obs-plugins/$NAME"
    cp "$HERE/$NAME/obs-hht-source.so" "$P/obs-hht-source.so"        # 新式: OBS 33+
    cp "$HERE/$NAME/obs-hht-source.so" "$P/bin/64bit/obs-hht-source.so"  # 旧式: OBS 27-32
    cp "$HERE/$NAME/data/"*.png "$P/data/"
    cp "$HERE/$NAME/data/"*.png "$P/data/obs-plugins/$NAME/"
    echo "已装到用户目录: $P"
fi

echo
echo "重启 OBS，在『来源 +』里应能看到『HHT 白板文档 (.enbx/.deck/.hht)』"
echo "如果看不到，看日志: ~/.config/obs-studio/logs/ 最新一份里搜 $NAME"
