#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=${ANDROID_HOME:?Set ANDROID_HOME}
ndk=${ANDROID_NDK_HOME:-$sdk/ndk/27.2.12479018}
bt=${BUILD_TOOLS:-$sdk/build-tools/35.0.0}
jar=${ANDROID_JAR:-$sdk/platforms/android-35/android.jar}
root=$PWD
out="$PWD/release/android"
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
source android/deps.sh
(cd android/netstack
    CC="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang" GOOS=android GOARCH=arm64 CGO_ENABLED=1 go build -mod=readonly -trimpath -buildmode=c-shared -ldflags="-s -w -extldflags=-Wl,-z,max-page-size=16384" -o "$tmp/libmesh.so" .)
cmake -DMESH_DIR="$tmp" -S . -B "$tmp/native" -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DCMAKE_BUILD_TYPE=Release
cmake --build "$tmp/native" -j6
mkdir -p "$tmp/classes" "$tmp/lib/arm64-v8a"
ff=$(bash android/ffmpeg.sh)
bash android/link-decoder.sh "$ff" "$tmp/lib/arm64-v8a/liborbvideo.so"
bash tools/notices.sh "$tmp/licenses" android
cp "$ff/COPYING.LGPLv2.1" "$tmp/licenses/FFmpeg-LGPL-2.1.txt"
cp android/ffmpeg.sh android/link-decoder.sh android/decoder.c android/FFmpeg-NOTICE.txt "$tmp/licenses/"
cp "$tmp/libmesh.so" "$tmp/native/liborbnet.so" "$tmp/lib/arm64-v8a/"
javac -cp "$deps/okhttp.jar:$deps/okio.jar:$deps/ftp.jar:$tmp/webkit.jar" -encoding UTF-8 -source 8 -target 8 -bootclasspath "$jar:$bt/core-lambda-stubs.jar" -d "$tmp/classes" android/*.java
"$bt/aapt2" compile --dir android/res -o "$tmp/res.zip"
python3 tools/android-assets.py "$tmp/assets"
"$bt/aapt2" link "$tmp/res.zip" -A "$tmp/assets" -I "$jar" --manifest android/AndroidManifest.xml -o "$tmp/base.apk"
cd "$tmp"
"$bt/d8" --min-api 26 --lib "$jar" --output . "$deps/okhttp.jar" "$deps/okio.jar" "$deps/ftp.jar" "$tmp/webkit.jar" classes/net/orbnet/mobile/*.class classes/com/github/catvod/crawler/*.class
jar uf base.apk classes.dex lib/arm64-v8a/*.so licenses/
"$bt/zipalign" -f 4 base.apk aligned.apk
source "$root/android/sign-dev.sh"
"$bt/apksigner" verify --verbose "$apk"
"$bt/aapt" dump badging "$apk" | grep -E 'package:|native-code:|launchable-activity:'
cp "$apk" "$out/"
cd "$out"
sha256sum "$apk" | tee "$apk.sha256"
