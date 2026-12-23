#!/usr/bin/env bash
set -euo pipefail
ndk=${ANDROID_NDK_HOME:-${ANDROID_HOME:?}/ndk/27.2.12479018}
ff=$1
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang" -Os -shared -fPIC -fvisibility=hidden \
  -I"$ff/include" -L"$ff/lib" -Wl,--gc-sections,--exclude-libs,ALL,-z,max-page-size=16384,-z,defs -s \
  "$(dirname "$0")/decoder.c" -lavformat -lavcodec -lswscale -lswresample -lavutil -landroid -lm -o "$2"
