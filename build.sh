#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
need() {
  for tool in "$@"; do
    command -v "$tool" >/dev/null || { echo "Missing tool: $tool (see BUILD.md)" >&2; exit 1; }
  done
}
need cmake curl python3
case "${1:-}" in
  windows|android)
    [[ $(uname -s)-$(uname -m) == Linux-x86_64 ]] || { echo "Run on Linux x86_64 or WSL2"; exit 1; }
    need go make sha256sum
    go version
    ;;
  macos) need xcrun lipo plutil gzip shasum codesign pkgbuild pkgutil otool ;;
  *) echo "Usage: bash build.sh windows|android|macos"; exit 2 ;;
esac
if [[ $1 != android ]]; then
  need node npm
  node -e 'if (+process.versions.node.split(".")[0]<18) throw Error("Node 18+ required")'
fi
case "$1" in
  windows)
    need x86_64-w64-mingw32-gcc x86_64-w64-mingw32-windres makensis
    exec bash build-release.sh ;;
  android)
    need javac java jar keytool flock tar xz
    sdk=${ANDROID_HOME:?Set ANDROID_HOME}
    bt=${BUILD_TOOLS:-$sdk/build-tools/35.0.0}
    ndk=${ANDROID_NDK_HOME:-$sdk/ndk/27.2.12479018}
    for file in "${ANDROID_JAR:-$sdk/platforms/android-35/android.jar}" "$ndk/build/cmake/android.toolchain.cmake" "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang" "$bt"/{aapt,aapt2,d8,apksigner,zipalign,core-lambda-stubs.jar}; do
      [[ -f "$file" ]] || { echo "Missing Android SDK file: $file"; exit 1; }
    done
    exec bash android/build.sh ;;
  macos) exec bash macos/build.sh ;;
esac
