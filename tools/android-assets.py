"""Prepare translated copies of trusted UI templates before APK packaging."""
import json
from pathlib import Path
import re
import shutil
import sys

dest = Path(sys.argv[1])
shutil.copytree("android/assets", dest)
shutil.copyfile("client/src/en.json", dest / "en.json")
words = json.loads((dest / "en.json").read_text(encoding="utf-8"))
for name in ("index.html", "app.js"):
    source = (dest / name).read_text(encoding="utf-8")
    def replace(match):
        value = words[match[0]]
        # The same plain label can occur in HTML, quoted JS or a template literal.
        if re.search(r"""['"\\$\x60<>\r\n]""", value):
            raise ValueError(f"Unsafe template label: {match[0]}")
        return value
    source = re.sub(r"[一-鿿]+", replace, source)
    source = source.replace('lang="zh-CN"', 'lang="en"')
    (dest / ("en-" + name)).write_text(source, encoding="utf-8")
