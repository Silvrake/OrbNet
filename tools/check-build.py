"""Check real payloads after a development build. Does not start the product."""
from pathlib import Path
import hashlib
import struct
import sys
import zipfile

def require(ok, message):
    if not ok:
        raise SystemExit("Failed: " + message)

root = Path("release")
require(len(sys.argv) == 2, "pass windows or android")
if sys.argv[1] == "windows":
    artifact = root/"OrbNet-Setup-2.2.9-Test-local-x64.exe"
    require(artifact.read_bytes().startswith(b"MZ"), "NSIS header")
    app = root/"app"
    for name in ("OrbNet.exe", "orbnetd.exe", "orbnat.dll", "clash-core.exe", "wintun.dll"):
        data = (app/name).read_bytes()
        offset = struct.unpack_from("<I", data, 60)[0]
        require(data[offset:offset+6] == b"PE\0\0\x64\x86", name)
    for name in ("OrbNet.exe", "orbnetd.exe"):
        require("2.2.9.0".encode("utf-16le") in (app/name).read_bytes(), name + " version")
    require(b"\xab\xcd\xefMaxMind.com" in (app/"country.mmdb").read_bytes()[-1024:], "MMDB metadata")
    for name in ("notices/LICENSE", "DBIP-LICENSE.txt", "NAT-LICENSES.txt", "notices/third_party/wintun/LICENSE.txt", "notices/third_party/Mihomo-LICENSE.txt"):
        require((app/name).stat().st_size > 0, name)
elif sys.argv[1] == "android":
    artifact = root/"android/OrbNet-Android-arm64-debug.apk"
    with zipfile.ZipFile(artifact) as apk:
        require(apk.testzip() is None, "APK CRC")
        for name in ("libmesh.so", "liborbnet.so", "liborbvideo.so"):
            data = apk.read("lib/arm64-v8a/" + name)
            require(str(Path.cwd()).encode() not in data, name + " embeds checkout path")
            require(data[:4] == b"\x7fELF" and data[18:20] == b"\xb7\0", name)
        for name in ("assets/Clash-LICENSE.txt", "licenses/LICENSE", "licenses/FFmpeg-LGPL-2.1.txt", "licenses/decoder.c",
                     "assets/index.html", "assets/app.js", "assets/en-index.html", "assets/en-app.js", "assets/en.json"):
            require(apk.getinfo(name).file_size > 0, name)
        for prefix in ("", "en-"):
            require(b"0.9.30" in apk.read("assets/" + prefix + "app.js"), "Android UI version")
            require(b"Orb.action(&quot;language&quot;" in apk.read("assets/" + prefix + "app.js"), "language selector")
        require(b"Lcom/github/catvod/crawler/Spider;" in apk.read("classes.dex"), "Spider ABI")
else:
    raise SystemExit("Use windows or android")
digest = hashlib.sha256(artifact.read_bytes()).hexdigest()
require(Path(str(artifact)+".sha256").read_text().split()[0] == digest, "SHA256")
print(artifact, artifact.stat().st_size, digest)
