#!/usr/bin/env bash
set -euo pipefail
dest=$1
for file in LICENSE THIRD_PARTY_NOTICES.md BUILD.md SOURCE_SNAPSHOT.md third_party/*.txt third_party/wintun/LICENSE.txt client/THIRD-PARTY-LICENSES.txt android/assets/Clash-LICENSE.txt; do
  mkdir -p "$dest/$(dirname "$file")"
  cp "$file" "$dest/$file"
done
# Include the original license headers and attribution without stripping notices.
for file in third_party/cjson/cJSON.c third_party/monocypher/*.c; do
  mkdir -p "$dest/$(dirname "$file")"
  cp "$file" "$dest/$file"
done
if [[ $2 != macos ]]; then
  cp "$(go env GOROOT)/LICENSE" "$dest/Go-LICENSE.txt"
fi
