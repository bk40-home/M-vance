#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SINGLE + PANEL SELECT LOWER on import (Kris 28 Nov 2026): a JP performance in SINGLE plays the part its common's
PANEL SELECT (0x12) names; M-vance's SINGLE plays its upper. So a performance that says SINGLE + LOWER comes in with
its two patches swapped, through both importers:
  firmware/src/mv_xfer.c   (xf_panel / xf_area) on the host build: into a slot and into the temporary area
  sim/bank/bank-model.js   (bankOf) the library / editor's file reader -- skipped when there is no node
Not swapped: PANEL UPPER, PANEL UPPER & LOWER (2), DUAL or SPLIT with LOWER, and the next performance after one.

  python3 tests/panel_lower_test.py [HOST_BINARY]   (default: builds build/host/mvance-panel)
Exit 0: all checks passed."""
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
checks = fails = 0


def check(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1
        print("FAIL", what)


def msgs(b):
    return [m.group(0) for m in re.finditer(rb"\xF0[^\xF7]*\xF7", b)]


def dt1(addr, body):
    s = (128 - (sum(addr) + sum(body)) % 128) % 128
    return bytes([0xF0, 0x41, 0x10, 0x00, 0x06, 0x12] + list(addr) + list(body) + [s, 0xF7])


def rq1(addr, size):
    s = (128 - (sum(addr) + sum(size)) % 128) % 128
    return bytes([0xF0, 0x41, 0x10, 0x00, 0x06, 0x11] + list(addr) + list(size) + [s, 0xF7])


def perf(a3, pp, name, mode, panel, up, lo):
    """a JP-8080 performance as a JP sends it: common (to 0x13), the upper patch in two, the lower in two"""
    com = list(name.ljust(16).encode()[:16]) + [mode, 60, panel, 64]
    return [dt1([a3, pp, 0x00, 0x00], com),
            dt1([a3, pp, 0x40, 0x00], up[:242]), dt1([a3, pp, 0x41, 0x72], up[242:]),
            dt1([a3, pp, 0x42, 0x00], lo[:242]), dt1([a3, pp, 0x43, 0x72], lo[242:])]


def run(exe, tmp, name, script, files):
    for fn, data in files.items():
        (tmp / fn).write_bytes(data)
    (tmp / (name + ".txt")).write_text(script.replace("$T", str(tmp)))
    subprocess.run([str(exe), str(tmp / name), str(tmp / (name + ".txt"))], capture_output=True, text=True, check=True)
    dump = tmp / (name + ".syx")
    return dump.read_bytes() if dump.exists() else b""


def patches(dump):
    """a dump's (upper, lower) patch bytes, program by program"""
    m = msgs(dump)
    return [(m[k + 1][10:-2], m[k + 2][10:-2]) for k in range(0, len(m), 4)]


def main():
    exe = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/host/mvance-panel"
    if len(sys.argv) < 2:
        exe.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["cc", "-O2", "-Wno-unused-function", "-DDINGHY_HOST", '-DAPP_VER="panel"', "-Ifirmware/hal",
                        "-Ifirmware/src", "-Ifirmware/gen", "-o", str(exe), "firmware/src/mvance.c",
                        "firmware/src/mv_dsp.c"], cwd=ROOT, check=True)
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        fac = patches(run(exe, tmp, "fac", "100 syx $T/rq.syx\n4000 end\n",
                          {"rq.syx": rq1([0x03, 0, 0, 0], [0, 64, 0, 0])}))
        a, b = fac[0][0], fac[1][0]             # two different patches, as the device holds them
        check(a != b, "two different patches to send")
        # slot: mode, panel -> swapped?
        cases = [(0, 0, 0, False), (1, 0, 1, True), (2, 0, 2, False), (3, 1, 1, False), (4, 2, 1, False),
                 (5, 0, 1, True), (6, 0, 0, False)]   # (6: straight after a swapped one)
        bank = b"".join(b"".join(perf(0x03, pp, f"PANEL {pp}", mode, panel, a, b)) for pp, mode, panel, _ in cases)
        got = patches(run(exe, tmp, "bank", "100 syx $T/b.syx\n3000 syx $T/rq.syx\n9000 end\n",
                          {"b.syx": bank, "rq.syx": rq1([0x03, 0, 0, 0], [0, len(cases), 0, 0])}))
        for (pp, mode, panel, sw), (up, lo) in zip(cases, got):
            want = (b, a) if sw else (a, b)
            check((up[16:], lo[16:]) == (want[0][16:], want[1][16:]),
                  f"slot {pp + 1}: KEY MODE {mode} PANEL {panel} -> {'swapped' if sw else 'as sent'}")
        # the temporary area (what plays): the same rule
        for panel, sw in ((1, True), (0, False)):
            d = run(exe, tmp, f"t{panel}", "100 syx $T/t.syx\n1000 syx $T/rq.syx\n4000 end\n",
                    {"t.syx": b"".join(perf(0x01, 0x00, "TEMP", 0, panel, a, b)),
                     "rq.syx": rq1([0x01, 0, 0, 0], [0, 0, 0x10, 0])})
            up, lo = patches(d)[0]
            want = (b, a) if sw else (a, b)
            check((up[16:], lo[16:]) == (want[0][16:], want[1][16:]), f"temporary area, PANEL {panel}")
        # user patches (02 bb pp): never swapped, even after a marked performance in the same slot
        d = run(exe, tmp, "user", "100 syx $T/u.syx\n2000 syx $T/rq.syx\n5000 end\n",
                {"u.syx": b"".join(perf(0x03, 0, "MARK", 0, 1, a, b)) + dt1([0x02, 0x00, 0x00, 0x00], b[:128]) +
                 dt1([0x02, 0x00, 0x01, 0x00], b[128:]), "rq.syx": rq1([0x03, 0, 0, 0], [0, 1, 0, 0])})
        check(patches(d)[0][0][16:] == b[16:], "a user patch after a marked performance: into the upper as ever")
        # bank-model.js: the same file read by the library / editor
        node = shutil.which("node")
        if node:
            (tmp / "bank.syx").write_bytes(bank)
            js = ("import { parseBankFile } from '" + (ROOT / "sim/bank/bank-model.js").as_uri() + "';\n"
                  "import { readFileSync } from 'fs';\n"
                  "const it = parseBankFile(readFileSync(process.argv[2]));\n"
                  "console.log(JSON.stringify(it.map(x => [Array.from(x.up), Array.from(x.lo)])));\n")
            (tmp / "p.mjs").write_text(js)
            out = subprocess.run([node, str(tmp / "p.mjs"), str(tmp / "bank.syx")], capture_output=True, text=True,
                                 check=True).stdout
            items = json.loads(out)
            check(len(items) == len(cases), f"bank-model: {len(cases)} performances read ({len(items)})")
            for (pp, mode, panel, sw), (up, lo) in zip(cases, items):
                want = (b, a) if sw else (a, b)
                check((bytes(up), bytes(lo)) == want, f"bank-model, performance {pp + 1}: "
                      f"{'swapped' if sw else 'as sent'}")
        else:
            print("note: bank-model.js not checked (no node)")
    print(f"panel_lower_test: {checks} checks, {fails} failed")
    return fails != 0


if __name__ == "__main__":
    sys.exit(main())
