#!/usr/bin/env bash
# One-shot release build on Linux:
#   1. cross-compile orbnetd.exe (mingw-w64 + CMake)  -> bin/orbnetd.exe
#   2. vite build of the React UI                      -> client/dist
#   3. Go + WebView2 desktop shell (shell/)            -> release/app/OrbNet.exe (+ daemon, wintun, mihomo)
#   4. makensis                                         -> release/OrbNet-Setup-<ver>-Test-local-x64.exe
#
# The UI runs in the system WebView2 runtime (Win11 built-in, Win10 via Edge) instead of a bundled
# Electron/Chromium, which keeps the installer small.
# Requirements: cmake, x86_64-w64-mingw32-gcc (+windres), node >= 18, Go (GO=/opt/go/bin/go), makensis.
# npm is optional: if missing, set NPM_CLI to a npm-cli.js.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CLIENT="$ROOT/client"
RELEASE="$ROOT/release"
BUILD_DIR="$ROOT/build_mingw"
SKIP_DAEMON="${SKIP_DAEMON:-0}"

log() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }

GO="${GO:-$(command -v go || echo /opt/go/bin/go)}"
for t in cmake x86_64-w64-mingw32-gcc x86_64-w64-mingw32-windres node makensis "$GO"; do
  command -v "$t" >/dev/null || { echo "missing tool: $t" >&2; exit 1; }
done

npm_run() {
  if command -v npm >/dev/null; then npm "$@"
  else node "${NPM_CLI:?Set NPM_CLI}" "$@"; fi
}

VERSION="$(node -p "require('$CLIENT/package.json').version")"

# ---------------------------------------------------------------- 1. daemon
if [ "$SKIP_DAEMON" != "1" ]; then
  log "Cross-compiling orbnetd.exe (MinGW-w64, Release)"
  cmake -S "$ROOT" -B "$BUILD_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-w64.cmake" \
        -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$BUILD_DIR" -j"$(nproc)"
fi
(cd "$ROOT" && python3 tools/desktop-deps.py windows bin)
for f in orbnetd.exe orbnetd.exe.manifest wintun.dll clash-core.exe country.mmdb; do
  [ -f "$ROOT/bin/$f" ] || { echo "bin/$f missing" >&2; exit 1; }
done

log "Building bundled user-space NAT (Go + gVisor)"
(cd "$ROOT/nat" && CGO_ENABLED=1 CC=x86_64-w64-mingw32-gcc GOOS=windows GOARCH=amd64 \
  "$GO" build -mod=readonly -trimpath -buildmode=c-shared -ldflags "-s -w" -o "$ROOT/bin/orbnat.dll" .)

# ---------------------------------------------------------------- 2. UI
(cd "$CLIENT" && npm_run ci --prefer-offline --ignore-scripts --no-audit --no-fund)
export GOFLAGS=-mod=readonly
log "Building React UI (vite)"
(cd "$CLIENT" && node node_modules/vite/bin/vite.js build)

# ---------------------------------------------------------------- 3. desktop shell
log "Building OrbNet.exe (Go + WebView2 shell)"
SHELL_DIR="$ROOT/shell"
rm -rf "$SHELL_DIR/dist" && cp -r "$CLIENT/dist" "$SHELL_DIR/dist"
x86_64-w64-mingw32-windres -I "$SHELL_DIR" "$SHELL_DIR/orbnet.rc" -O coff -o "$SHELL_DIR/rsrc_windows_amd64.syso"
APP_DIR="$RELEASE/app"
rm -rf "$APP_DIR" "$RELEASE/win-unpacked" && mkdir -p "$APP_DIR"
(cd "$SHELL_DIR" && CGO_ENABLED=0 GOOS=windows GOARCH=amd64 GOFLAGS="-mod=readonly" \
   "$GO" build -trimpath -ldflags "-s -w -H windowsgui -X main.version=$VERSION" -o "$APP_DIR/OrbNet.exe" .)
for f in orbnetd.exe orbnetd.exe.manifest orbnat.dll wintun.dll clash-core.exe country.mmdb; do
  cp "$ROOT/bin/$f" "$APP_DIR/"
done

cp "$ROOT/bin/DBIP-LICENSE.txt" "$APP_DIR/"
(cd "$ROOT" && bash tools/notices.sh "$APP_DIR/notices" windows)
# Include dependency notices alongside the runtime.
(
  cd "$ROOT/nat"
  for mod in gvisor.dev/gvisor github.com/google/btree golang.org/x/sys golang.org/x/time golang.org/x/exp; do
    dir=$("$GO" list -m -f '{{.Dir}}' "$mod")
    echo "$mod"
    cat "$dir/LICENSE"
    echo
  done
  echo "Go runtime"
  cat "$("$GO" env GOROOT)/LICENSE"
) > "$APP_DIR/NAT-LICENSES.txt"

# ---------------------------------------------------------------- 4. installer
OUT="$RELEASE/OrbNet-Setup-$VERSION-Test-local-x64.exe"
log "Building NSIS installer -> $OUT"
makensis -V2 \
  -DAPP_VERSION="$VERSION" \
  -DSRC_DIR="$APP_DIR" \
  -DOUT_FILE="$OUT" \
  -DICON_FILE="$CLIENT/build-res/icon.ico" \
  "$CLIENT/build-res/orbnet.nsi"

log "Done"
ls -lh "$OUT"
(cd "$RELEASE" && sha256sum "$(basename "$OUT")" > "$OUT.sha256")
