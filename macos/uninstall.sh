#!/bin/bash
set -euo pipefail
if pgrep -x 'OrbNet|orbnetd|orbnet-helper' >/dev/null; then
    echo 'Quit OrbNet and stop the helper first.'
    exit 1
fi
app=/Applications/OrbNet.app
[[ -d "$app" && ! -L "$app" ]]
[[ $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$app/Contents/Info.plist") == com.orbnet.member ]]
backup="/Applications/OrbNet-disabled-$(date +%Y%m%d%H%M%S).backup"
[[ ! -e "$backup" ]]
sudo mv "$app" "$backup"
if pkgutil --pkg-info com.orbnet.member >/dev/null; then
    sudo pkgutil --forget com.orbnet.member
fi
echo "App archived at $backup. Identity preserved in ~/.orbnet."
