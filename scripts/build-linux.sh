#!/usr/bin/env bash
# 构建普通 Linux (x86_64) 版插件包
#
# 不需要 libobs 开发包：Linux 共享库里对 libobs 的引用保持未定义即可，
# 运行时由 OBS 进程自己的 libobs.so 解析（dlopen RTLD_NOW 可过）。
# 因此只需要 obs 头文件 + zlib。
#
# 依赖：
#   - OBS 源码头文件（只需 *.h/*.hpp）：https://github.com/obsproject/obs-studio
#   - simde 头：apt install libsimde-dev，或 https://github.com/simd-everywhere/simde
#   - zlib：apt install zlib1g-dev
#   - 可选（要 GTK 播放控制条）：apt install libgtk-3-dev libfreetype-dev
#
# 用法：./scripts/build-linux.sh [obs头目录] [simde头目录]
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
OBS_INC="${1:-/usr/include/obs}"
SIMDE_INC="${2:-/usr/include}"
VER="1.2.0"
OUT="$ROOT/pkglinux/seewo-whiteboard-player-$VER-linux-x86_64"

# obsconfig.h：系统装的 obs-studio-dev 会带；源码目录没有就补一个
if [[ ! -f "$OBS_INC/obsconfig.h" ]]; then
    cat > "$OBS_INC/obsconfig.h" <<'EOF'
#pragma once
#define OBS_DATA_PATH "/usr/share/obs"
#define OBS_PLUGIN_PATH "/usr/lib/obs-plugins"
#define OBS_PLUGIN_DESTINATION "obs-plugins"
#define OBS_RELEASE_CANDIDATE 0
#define OBS_BETA 0
EOF
    echo "已生成 $OBS_INC/obsconfig.h"
fi

SRCS="src/hht_core.cpp src/deck.cpp src/enbx_anim.cpp src/png_decode.cpp \
src/net_source.cpp src/media_player.cpp src/obs_hht_source.cpp src/obs_net_source.cpp"

EXTRA_CFLAGS=""; EXTRA_LIBS=""
# 有 GTK3 就带上播放控制条
if pkg-config --exists gtk+-3.0 && pkg-config --exists freetype2; then
    echo "检测到 GTK3 + freetype：编译带播放控制条"
    EXTRA_CFLAGS="-DHHT_HAVE_GTK -DHHT_HAVE_FREETYPE $(pkg-config --cflags gtk+-3.0 freetype2)"
    EXTRA_LIBS="$(pkg-config --libs gtk+-3.0 freetype2)"
else
    echo "无 GTK3/freetype：编译不带播放控制条的版本"
fi

rm -rf "$OUT"
mkdir -p "$OUT/obs-hht-source/bin/64bit" "$OUT/obs-hht-source/data/obs-plugins/obs-hht-source"

g++ -shared -fPIC -std=c++17 -O2 -pthread \
    -I"$OBS_INC" -I"$SIMDE_INC" -Isrc $EXTRA_CFLAGS \
    -o "$OUT/obs-hht-source/obs-hht-source.so" $SRCS \
    $EXTRA_LIBS -lz

cp "$OUT/obs-hht-source/obs-hht-source.so" "$OUT/obs-hht-source/bin/64bit/"
cp data/obs-plugins/obs-hht-source/icon.png data/obs-plugins/obs-hht-source/icon@256.png \
   "$OUT/obs-hht-source/data/"
cp data/obs-plugins/obs-hht-source/icon.png data/obs-plugins/obs-hht-source/icon@256.png \
   "$OUT/obs-hht-source/data/obs-plugins/obs-hht-source/"
cp installer-linux/install.sh installer-linux/uninstall.sh installer-linux/README-Linux.txt "$OUT/"
chmod +x "$OUT"/*.sh

tar czf "$ROOT/Seewo-Whiteboard-Player-$VER-linux-x86_64.tar.gz" -C "$ROOT/pkglinux" "$(basename "$OUT")"
ls -lh "$OUT/obs-hht-source/obs-hht-source.so" "$ROOT/Seewo-Whiteboard-Player-$VER-linux-x86_64.tar.gz"
echo
echo "自检："
ldd "$OUT/obs-hht-source/obs-hht-source.so" | grep -E "gtk|freetype|z\.so|not found" || true
nm -D --defined-only "$OUT/obs-hht-source/obs-hht-source.so" | grep -E "obs_module|obs_current" || true
