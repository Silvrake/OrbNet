"""Download pinned upstream archives, never execute downloaded programs."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import zipfile

cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home()/".cache"))/"orbnet-desktop"
cache.mkdir(parents=True, exist_ok=True)


def fetch(url, digest):
    path = cache/url.split("/")[-1]
    if not path.exists():
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            part = Path(tmp)/"download"
            subprocess.run(["curl", "-fsSL", "--proto", "=https", "--retry", "3",
                            "--max-time", "300", url, "-o", str(part)], check=True)
            if hashlib.sha256(part.read_bytes()).hexdigest() != digest:
                raise ValueError("Invalid SHA256: " + url)
            part.replace(path)
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError("Invalid cached archive: " + str(path))
    return path


def country_db(raw):
    # The locked sapics file contains 24-bit nodes, a 16-byte separator,
    # then {country_code: XX} records. Mihomo expects {country: {iso_code: XX}}.
    count = 0x14de35
    start = count * 6 + 16
    end = raw.rindex(b"\xab\xcd\xefMaxMind.com")
    records = bytearray()
    offsets = {}
    cursor = start
    while cursor < end:
        key = b"\xe1Lcountry_codeB" if cursor == start else b"\xe1\x20\x01B"
        if not raw.startswith(key, cursor):
            raise ValueError("Unexpected DB-IP schema")
        code = raw[cursor+len(key):cursor+len(key)+2]
        offsets[count+16+cursor-start] = count+16+len(records)
        records.extend(b"\xe1Gcountry\xe1Hiso_codeB" + code)
        cursor += len(key)+2
    tree = bytearray(raw[:start])
    for pos in range(0, count*6, 3):
        ptr = int.from_bytes(tree[pos:pos+3], "big")
        if ptr > count:
            tree[pos:pos+3] = offsets[ptr].to_bytes(3, "big")
    return bytes(tree + records + raw[end:])


def prepare(platform, output):
    output.mkdir(parents=True, exist_ok=True)
    db = fetch("https://registry.npmjs.org/@ip-location-db/dbip-country-mmdb/-/dbip-country-mmdb-2.3.2026060120.tgz",
               "5340f28d08f4e666473e0c5dc1c40d9db457ad00603d1f725fb4d8621c624239")
    with tarfile.open(db) as archive:
        raw = archive.extractfile("package/dbip-country.mmdb").read()
        (output/("Country.mmdb" if platform == "macos" else "country.mmdb")).write_bytes(country_db(raw))
        (output/"DBIP-LICENSE.txt").write_bytes(archive.extractfile("package/DBIP-LICENSE").read())
    if platform == "windows":
        wt = fetch("https://www.wintun.net/builds/wintun-0.14.1.zip",
                   "07c256185d6ee3652e09fa55c0b673e2624b565e02c4b9091c79ca7d2f24ef51")
        with zipfile.ZipFile(wt) as archive:
            if archive.read("wintun/LICENSE.txt").split() != Path("third_party/wintun/LICENSE.txt").read_bytes().split():
                raise ValueError("Wintun license mismatch")
            (output/"wintun.dll").write_bytes(archive.read("wintun/bin/amd64/wintun.dll"))
        core = fetch("https://github.com/MetaCubeX/mihomo/releases/download/v1.19.35/mihomo-windows-amd64-compatible-v1.19.35.zip",
                     "ef7dd4dfd66a3c0f89325b6a69a946ca0962f5419c2e35df70d64647cde5dc6a")
        with zipfile.ZipFile(core) as archive:
            (output/"clash-core.exe").write_bytes(archive.read("mihomo-windows-amd64-compatible.exe"))


if __name__ == "__main__":
    if sys.argv[1:] == ["source"]:
        # Keep the source archive outside the app and the source checkout.
        print(fetch("https://codeload.github.com/MetaCubeX/mihomo/tar.gz/refs/tags/v1.19.35",
                    "e12ba99db5c0d551c32d1701e86e06827942c2e87e675570cdcffacc08fa5647"))
        sys.exit(0)
    if len(sys.argv) != 3 or sys.argv[1] not in ("windows", "macos"):
        sys.exit("usage: desktop-deps.py windows|macos OUTPUT")
    prepare(sys.argv[1], Path(sys.argv[2]))
