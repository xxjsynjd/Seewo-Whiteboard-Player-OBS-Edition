#!/bin/sh
# 在 Linux 上交叉编译 Windows x64 版（llvm-mingw + 从 OBS 官方安装包提取 obs 导入库）
#
# 依赖（自己准备，脚本不下载）：
#   1) llvm-mingw 的 Linux 版：https://github.com/mstorsjo/llvm-mingw/releases
#      解压后把 bin 目录填到 MINGW_BIN
#   2) OBS Studio Windows 安装包（解压出 bin/64bit/obs.dll 和 libobs 头文件）
#   3) zlib 源码交叉编译出的 libz.a
#
# 用法：MINGW_BIN=... OBS_DLL=... OBS_INC=... ZLIB=... sh scripts/build-windows.sh
set -e
: "${MINGW_BIN:?llvm-mingw bin 目录}"
: "${OBS_DLL:?obs.dll 路径}"
: "${OBS_INC:?libobs 头文件目录}"
: "${ZLIB:?zlib 源码目录（含 libz.a 与 zlib.h）}"

OUT=${OUT:-build_hht.dll}
WORK=${WORK:-/tmp/hht-win}
mkdir -p "$WORK"

# 1) obs.dll -> obs.def（解析 PE 导出表，跳过 C++ 修饰名）
[ -f "$WORK/obs.def" ] || python3 "$(dirname "$0")/pe_exports.py" "$OBS_DLL" "$WORK/obs.def"
# 2) def -> 导入库
[ -f "$WORK/libobs.a" ] || "$MINGW_BIN/x86_64-w64-mingw32-dlltool" -d "$WORK/obs.def" -D obs.dll -l "$WORK/libobs.a"
# 3) 只导出 OBS 需要的入口
cat > "$WORK/hht.def" <<'DEF'
LIBRARY obs-hht-source.dll
EXPORTS
    obs_module_load
    obs_module_ver
    obs_module_set_pointer
    obs_current_module
DEF

# 4) 编译
"$MINGW_BIN/x86_64-w64-mingw32-clang++" -shared -std=c++17 -O2 -pthread \
  -I"$OBS_INC" -I"$ZLIB" -Isrc \
  -o "$OUT" \
  src/hht_core.cpp src/deck.cpp src/enbx_anim.cpp src/png_decode.cpp \
  src/net_source.cpp src/media_player.cpp src/obs_hht_source.cpp src/obs_net_source.cpp \
  "$WORK/hht.def" "$WORK/libobs.a" "$ZLIB/libz.a" \
  -static-libgcc -static-libstdc++ -Wl,--exclude-all-symbols
echo "built: $OUT"
