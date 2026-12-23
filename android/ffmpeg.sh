#!/usr/bin/env bash
set -euo pipefail
version=8.1.4
sha=8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac
base="${XDG_CACHE_HOME:-$HOME/.cache}/orbnet-android"
mkdir -p "$base"
base=$(realpath "$base")
src=ffmpeg-$version.tar.xz
url=https://ffmpeg.org/releases/$src
archive="$base/$src"
exec 9>"$base/ff.lock"
flock 9
valid() {
  [[ -f "$1" ]] && [[ $(sha256sum < "$1") == "$sha  -" ]]
}
download() {
  local client=$1 attempt
  for attempt in 1 2; do
    echo "FFmpeg $version: $client attempt $attempt/2" >&2
    if "$client" -q --fail --silent --show-error --location --max-redirs 5 \
      --proto '=https' --proto-redir '=https' --connect-timeout 15 --max-time 180 \
      --speed-time 25 --speed-limit 1024 "$url" > "$part"; then
      if valid "$part"; then
        mv -fT -- "$part" "$archive" || return 1
        return 0
      fi
      echo "FFmpeg: SHA-256 mismatch, rejecting download" >&2
    fi
    if [[ $attempt == 1 ]]; then sleep 2; fi
  done
  return 1
}
if ! valid "$archive"; then
  part=$(mktemp "$base/.ffmpeg-download.XXXXXX")
  trap 'rm -f -- "$part"' EXIT
  trap 'exit 130' INT
  trap 'exit 143' TERM
  trap 'exit 129' HUP
  if ! download curl; then
    host=/mnt/c/Windows/System32/curl.exe
    if [[ ${ORBNET_WSL_HOST_DOWNLOAD:-1} != 1 || ! -x $host ]] ||
       ! grep -qi microsoft /proc/sys/kernel/osrelease || ! download "$host"; then
      echo "FFmpeg: verified download unavailable. See BUILD.md for offline preparation." >&2
      exit 1
    fi
  fi
  trap - EXIT INT TERM HUP
fi
valid "$archive" || { echo "FFmpeg archive failed SHA-256 verification" >&2; exit 1; }
echo "$src: verified SHA-256 $sha" >&2
if [[ ${1:-} == --fetch-only ]]; then
  echo "$archive"
  exit 0
fi
ndk=${ANDROID_NDK_HOME:-${ANDROID_HOME:?}/ndk/27.2.12479018}
tool="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
tag=$(cat "$0" "$ndk/source.properties" | sha256sum | cut -c1-16)
dest="$base/ff-$tag"
echo "$dest"
exec 1>&2
if [[ -e "$dest/ok" ]]; then exit 0; fi
cd "$base"
tmp=$(mktemp -d "$base/ff-build.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
tar xJf "$src" --strip-components=1 -C "$tmp"
cd "$tmp"
./configure --target-os=android --arch=aarch64 --enable-cross-compile --enable-pic --enable-small \
 --cc="$tool/aarch64-linux-android26-clang" --ar="$tool/llvm-ar" --nm="$tool/llvm-nm" \
 --ranlib="$tool/llvm-ranlib" --strip="$tool/llvm-strip" --disable-autodetect --disable-everything \
 --disable-programs --disable-doc --disable-debug --disable-avdevice --disable-avfilter \
 --disable-symver --disable-iconv --disable-vulkan --disable-hwaccels \
 --enable-protocol=http,tcp,crypto --enable-demuxer=hls,flv,mov,matroska,avi,mpegts,mpegps \
 --enable-parser=h264,hevc,aac,mpegaudio,mpeg4video,mpegvideo,opus,vp9 \
 --enable-decoder=h264,hevc,flv,mpeg4,vp6f,vp6a,vp8,vp9,mpeg2video,aac,mp3,opus,vorbis,pcm_s16le \
 --extra-cflags="-Oz -ffunction-sections -fdata-sections -fvisibility=hidden" --prefix="$dest"
make -j${JOBS:-10} >/dev/null
make install-libs install-headers >/dev/null
cp COPYING.LGPLv2.1 config.h "$dest"
touch "$dest/ok"
