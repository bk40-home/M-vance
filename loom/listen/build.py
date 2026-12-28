#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The listening page: one HTML file with the Loom module inside.  python3 loom/listen/build.py MODULE.wasm OUT.html"""
import base64, json, sys
from pathlib import Path
here = Path(__file__).resolve().parent
read = lambda p: p.read_text(encoding="utf-8")
page = read(here / "page.html")
for tag, text in (("/*UNIT*/", read(here / "unit.js")), ("/*WORKLET*/", json.dumps(read(here / "worklet.js"))),
                  ("/*WASM*/", base64.b64encode(Path(sys.argv[1]).read_bytes()).decode()),
                  ("/*MANIFEST*/", json.dumps(json.loads(read(here.parent / "port/manifest.json")), ensure_ascii=False))):
    assert page.count(tag) == 1, tag
    page = page.replace(tag, text)
Path(sys.argv[2]).write_text(page, encoding="utf-8")
print(sys.argv[2], len(page) // 1024, "KB")
