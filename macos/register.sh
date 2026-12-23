#!/bin/bash
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
label=com.orbnet.member.helper
base=/Library/PrivilegedHelperTools/$label
plist=/Library/LaunchDaemons/$label.plist
[[ $EUID == 0 && $1 =~ ^[1-9][0-9]{0,8}$ && $(stat -f %u /dev/console) == "$1" ]]
tmp=$(mktemp /Library/LaunchDaemons/.orbnet.XXXXXX)
trap 'rm -f "$tmp"' EXIT
sed "s/@UID@/$1/g" "$base.template" > "$tmp"
plutil -lint "$tmp" >/dev/null
chmod 644 "$tmp"
if launchctl print system/$label >/dev/null 2>&1; then
    launchctl bootout system/$label
fi
mv -f "$tmp" "$plist"
launchctl bootstrap system "$plist" || { rm -f "$plist"; exit 1; }
