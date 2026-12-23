#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || { echo "Use native Apple Silicon macOS"; exit 1; }
export MACOSX_DEPLOYMENT_TARGET=13.0
work=$(mktemp -d)
out=$(mktemp -d "$PWD/OrbNet-output.XXXXXX")
root="$work/root"
app="$root/Applications/OrbNet.app"
base="$root/Library/PrivilegedHelperTools/com.orbnet.member.helper"
mkdir -p "$(dirname "$base")"
bin="$app/Contents/MacOS"
res="$app/Contents/Resources"
mkdir -p "$bin" "$res" "$work/web"
echo "Output $out"
xcrun --show-sdk-version
cmake -S . -B "$work/core" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64     -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$bin"
cmake --build "$work/core" --parallel
(cd "$work" && "$bin/orbnetd" --selftest)

xcrun swiftc -swift-version 5 -target arm64-apple-macos13.0 -O macos/main.swift -o "$bin/OrbNet"
xcrun swiftc -swift-version 5 -target arm64-apple-macos13.0 -O macos/proxy.swift -o "$bin/orbnet-proxy"
"$bin/orbnet-proxy" --selftest
archive=${MIHOMO_ARCHIVE:-$work/mihomo.gz}
if [[ ! -f "$archive" ]]; then
    [[ -z "${MIHOMO_ARCHIVE:-}" ]] || exit 2
    curl --fail --silent --show-error --location --proto '=https' --max-time 180 \
      https://github.com/MetaCubeX/mihomo/releases/download/v1.19.35/mihomo-darwin-arm64-v1.19.35.gz -o "$archive"
fi
echo "82964a173f0c8741e22cf361dd9b78da1e8840c02ec0a1af6b5aa849a684aed7  $archive" | shasum -a 256 -c -
gzip -dc "$archive" > "$bin/mihomo"
chmod 755 "$bin/mihomo"
python3 tools/desktop-deps.py macos "$res"
bash tools/notices.sh "$res/notices" macos
cp client/package*.json "$work/web"
cp -R client/src "$work/web"
(cd "$work/web" && npm ci --ignore-scripts --no-audit --no-fund &&
 node_modules/.bin/esbuild src/main.jsx --bundle --minify --loader:.svg=dataurl --define:__ORBNET_MAC_CONSOLE__=true --outfile="$res/app.js")
cp macos/OrbNet.icns macos/StatusTemplate*.png "$res"
cp macos/index.html "$res"
cp macos/Info.plist "$app/Contents/"
plutil -lint "$app/Contents/Info.plist"
for exe in "$bin"/*; do
    lipo "$exe" -verify_arch arm64
    otool -L "$exe"
    codesign --force --options runtime --sign "${APP_IDENTITY:--}" "$exe"
done
hash=$(codesign -dv --verbose=4 "$bin/orbnetd" 2>&1 | sed -n 's/^CDHash=//p')
[[ "$hash" =~ ^[a-f0-9]{40}$ ]]
sed "s/@HASH@/$hash/g" macos/helper.plist > "$base.template"
cp "$base.template" "$res/helper.plist"
install -m 755 macos/register.sh "$base.register"
xcrun clang -Wall -Wextra -O2 -arch arm64 macos/helper.c -framework Security -framework CoreFoundation -o "$base"
codesign --force --options runtime --sign "${APP_IDENTITY:--}" "$base"
codesign --verify --strict "$base"
"$base" --selftest
xcrun clang -Wall -Wextra macos/helper_test.c -framework Security -framework CoreFoundation -o "$work/peer"
codesign --force --options runtime -s - "$work/peer"
"$work/peer" "$(codesign -dv --verbose=4 "$work/peer" 2>&1 | sed -n 's/^CDHash=//p')"
codesign --force --options runtime --sign "${APP_IDENTITY:--}" "$app"
codesign --verify --deep --strict --verbose=2 "$app"
sign=()
if [[ -n "${INSTALLER_IDENTITY:-}" ]]; then
    [[ -n "${APP_IDENTITY:-}" ]] || exit 2
    sign=(--sign "$INSTALLER_IDENTITY")
fi
cp -R "$app" "$out/OrbNet.app"
pkgbuild --analyze --root "$root" "$work/components.plist"
plutil -replace 0.BundleIsRelocatable -bool NO "$work/components.plist"
pkgbuild --root "$root" --ownership recommended --component-plist "$work/components.plist" --install-location / --identifier com.orbnet.member --version "$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")" ${sign[@]+"${sign[@]}"} "$out/OrbNet.pkg"
(cd "$out" && pkgutil --payload-files OrbNet.pkg && shasum -a 256 OrbNet.pkg > SHA256SUMS)
echo "Output $out"
echo "Temporary build and self-test data $work"
