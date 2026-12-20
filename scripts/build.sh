#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
DIST_DIR="$ROOT_DIR/dist"
GPP="/mnt/c/msys64/ucrt64/bin/g++.exe"

mkdir -p "$DIST_DIR"

WIN_ROOT="$(wslpath -w "$ROOT_DIR")"
echo "Building MSIMG32.dll from $WIN_ROOT ..."

"$GPP" -std=c++17 -O2 -Wall -Wextra \
    -shared -static-libgcc -static-libstdc++ \
    -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 \
    -Wl,--enable-stdcall-fixup \
    "$WIN_ROOT\\src\\dllmain.cpp" \
    "$WIN_ROOT\\src\\translator.cpp" \
    "$WIN_ROOT\\src\\hooks.cpp" \
    "$WIN_ROOT\\src\\msimg32.def" \
    -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic \
    -luser32 -lgdi32 -lcomctl32 -lcomdlg32 \
    -o "$WIN_ROOT\\dist\\MSIMG32.dll" < /dev/null

cp -f "$ROOT_DIR/data/vesta_zh_cn.json" "$DIST_DIR/vesta_zh_cn.json"
echo "Build succeeded: $DIST_DIR/MSIMG32.dll"
ls -lh "$DIST_DIR"
