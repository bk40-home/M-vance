#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
"""An FM-1 package from the fm1-base build, before it is published: both installers read it and find it whole
(tools/fm1_install.py; fm1-kit's fm1ota.js, the firmware page's), under JT-80x0's identity, and the page's manifest
lists it. A release's identity has to be a higher number than every release before it.

  python3 tests/package_test.py PACKAGE.fwsc .."""
import json, re, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_install as I  # noqa: E402

V49 = 968089                                     # FM-1_968089: v4.9, the last release on Dinghy
JS = """import {readFileSync} from "node:fs"; import {pathToFileURL} from "node:url";
const O = await import(pathToFileURL(process.argv[1]).href), p = O.loadPackage(readFileSync(process.argv[2]));
console.log(p.product + " " + p.image.length + " " + O.sameKeyboard("FM-1_968089", p.product));"""
bad = 0


def ok(cond, what):
    global bad
    print(f"{what:<74} {'ok' if cond else 'FAIL'}")
    bad += not cond


for f in map(Path, sys.argv[1:]):
    product, image = I.load_package(str(f), False)
    m = re.fullmatch(r"jt80x0-(\d+)\.(\d+)(?:\.(\d+))?\.fwsc", f.name)
    want = "FM-1_96808" + ("".join(f"{int(x or 0):02}" for x in m.groups()) if m else "00")
    ok(product == want, f"{f.name}: identity {product}")
    if m:
        ok(int(product.split("_")[1]) > V49, "newer than v4.9's, by number")
    js = subprocess.run(["node", "--input-type=module", "-e", JS, str(ROOT / "third_party/fm1-kit/web/fm1ota.js"), str(f)], capture_output=True, text=True)
    ok(js.stdout.split() == [product, str(len(image)), "true"], "the firmware page's installer: the same identity and image" + js.stderr[-300:])
    with tempfile.TemporaryDirectory() as t:
        subprocess.run([sys.executable, str(ROOT / "tools/flash_manifest.py"), "--version", "0", "--out", t, str(f)], check=True, stdout=subprocess.DEVNULL)
        e = json.loads((Path(t) / "latest.json").read_text())["files"]
        ok(len(e) == 1 and e[0]["product"] == product, "the firmware page's manifest")
sys.exit(bad != 0 or len(sys.argv) < 2)
