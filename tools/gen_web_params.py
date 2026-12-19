#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Make sim/jt/js/gen/params.gen.js: JT-80x0's patch and performance parameters for the web panel.

  python3 tools/gen_web_params.py            (run from the repo root; sim/build.sh runs it)

The web panel is the JT-8000 controller page's (Kris 19 Dec 2026: claude/jt80x0-web-app-proposal-2026-12-19.md,
revision 1). Its controls read a parameter table in the JT-8000's own shape (web/js/gen/params.gen.js there:
key, label, type, min, max, def, options, ...), so this writes M-vance's table in that shape, read from the one
source, firmware/gen/mv_params.h (made by tools/gen_params.py): nothing here is typed twice.

  key        the enum name without MV_P_, lower case: MV_P_CUTOFF -> "cutoff"; the performance bytes (mv_perf.h)
             are "pf_mode", "pf_split", ...
  type       "select" (a name list: MV_D_ENUM) or "int"
  min/max    shown values: the stored range less the centre (a signed value shows -64..+63)
  bmin/bmax  the stored range, and off / size / centre / disp / cc / sec as mv_params.h has them: the panel's
             backend turns a value into patch bytes with these (P2)
  PATCH_INIT the init patch's 248 bytes (MV_PATCH_INIT): the page's MENU › PATCH › INIT
The output is committed with the page (as gen_seq_ccs.py's), so serving docs/ needs no Python."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "firmware/gen/mv_params.h"
OUT = ROOT / "sim/jt/js/gen/params.gen.js"

DISP = ["num", "signed", "enum", "cent", "range", "inv"]       # enum mv_disp, in order
# the performance bytes (firmware/src/mv_perf.h MV_PF_*), as the FM-1's PERFORM pages show them
PERF = [
    ("pf_mode", 0, "KEY MODE", ["SINGLE", "DUAL", "SPLIT"], 0, 2, 0, 0),
    ("pf_split", 1, "SPLIT", None, 0, 127, 60, 0),
    ("pf_bal", 2, "BALANCE", None, 0, 127, 64, 64),
    ("pf_vsplit", 3, "VOICES", None, 0, 6, 3, 0),
    ("pf_chlo", 4, "CH LOWER", None, 0, 16, 0, 0),
    ("pf_chup", 5, "CH UPPER", None, 0, 16, 0, 0),
    ("pf_arp", 6, "ARP PART", ["AUTO", "UPPER", "LOWER", "BOTH"], 0, 3, 0, 0),
]


def die(msg):
    print(f"gen_web_params: {msg}", file=sys.stderr)
    sys.exit(1)


def main():
    h = SRC.read_text()
    ids = re.findall(r"^\s*MV_P_(\w+)\s*=\s*(\d+),", h, re.M)
    secs = re.search(r"enum mv_sec \{([^}]*)\}", h)
    names = dict(re.findall(r'static const char \*const (MV_N_\w+)\[\] = \{(.*?)\};', h))
    body = re.search(r"MV_PARAMS\[MV_NPARAMS\] = \{(.*?)\n\};", h, re.S)
    if not ids or not secs or not body:
        die(f"{SRC} is not in the shape expected (MV_P_* enum, enum mv_sec, MV_PARAMS[])")
    sec_names = [s.strip()[len("MV_SEC_"):] for s in secs.group(1).split(",") if s.strip() and s.strip() != "MV_NSEC"]
    rows = re.findall(r'\{(\d+), (\d+), (\d+), (\d+), (\d+), (\d+), MV_D_(\w+), MV_SEC_(\w+), MV_ST_\w+, (\d+), '
                      r'"([^"]*)", (\w+)\}', body.group(1))
    if len(rows) != len(ids):
        die(f"{len(ids)} parameters in the enum but {len(rows)} rows in MV_PARAMS")
    out = []
    for (name, idx), r in zip(sorted(ids, key=lambda t: int(t[1])), rows):
        off, size, bmin, bmax, dflt, centre, disp, sec, cc, label, nm = r
        off, size, bmin, bmax, dflt, centre, cc = map(int, (off, size, bmin, bmax, dflt, centre, cc))
        p = {"id": int(idx), "key": name.lower(), "name": name.replace("_", " "), "label": label,
             "off": off, "size": size, "bmin": bmin, "bmax": bmax, "centre": centre,
             "disp": disp.lower(), "sec": sec, "cc": None if cc == 255 else cc, "curve": "lin", "unit": "",
             "scope": "Patch", "section": sec_names.index(sec)}
        if disp == "ENUM":
            if nm not in names:
                die(f"{name}: no name list {nm}")
            opts = json.loads("[" + names[nm] + "]")
            if len(opts) != bmax - bmin + 1:
                die(f"{name}: {len(opts)} names for {bmax - bmin + 1} values")
            p.update(type="select", widget="combo", min=0, max=len(opts) - 1, mid=0, def_=dflt - bmin,
                     bipolar=False, options=opts)
        else:
            c = centre if disp in ("SIGNED", "CENT", "RANGE") else 0
            p.update(type="int", widget="knob", min=bmin - c, max=bmax - c, mid=0, def_=dflt - c,
                     bipolar=c != 0, options=[])
        out.append(p)
    n = len(out)
    for i, (key, off, label, opts, bmin, bmax, dflt, centre) in enumerate(PERF):
        p = {"id": n + i, "key": key, "name": label, "label": label, "pf": off, "size": 1, "bmin": bmin,
             "bmax": bmax, "centre": centre, "disp": "enum" if opts else ("signed" if centre else "num"),
             "sec": "PERF", "cc": None, "curve": "lin", "unit": "", "scope": "Performance",
             "section": len(sec_names)}
        if opts:
            p.update(type="select", widget="combo", min=0, max=len(opts) - 1, mid=0, def_=dflt, bipolar=False,
                     options=opts)
        else:
            p.update(type="int", widget="knob", min=bmin - centre, max=bmax - centre, mid=0, def_=dflt - centre,
                     bipolar=centre != 0, options=[])
        out.append(p)
    for p in out:                                  # (def is a Python keyword: def_ above)
        p["def"] = p.pop("def_")
    lines = [
        "// SPDX-License-Identifier: GPL-3.0-only",
        "// GENERATED by tools/gen_web_params.py from firmware/gen/mv_params.h (and mv_perf.h's bytes): do not edit.",
        "// JT-80x0's parameters in the JT-8000 web panel's table shape (web/js/gen/params.gen.js there).",
        "export const SECTIONS = " + json.dumps(sec_names + ["PERF"]) + ";",
        "export const PARAMS = [",
    ]
    lines += ["  " + json.dumps(p, ensure_ascii=False) + "," for p in out]
    lines += ["];"]
    init = re.search(r"MV_PATCH_INIT\[248\] = \{(.*?)\};", h, re.S)   # the init patch (the screen's MENU › INIT)
    if not init:
        die("no MV_PATCH_INIT in mv_params.h")
    vals = [int(v) for v in init.group(1).replace("\n", " ").split(",") if v.strip()]
    if len(vals) != 248:
        die(f"MV_PATCH_INIT has {len(vals)} bytes, not 248")
    lines += ["// the init patch: every byte at the JE default, named INIT PATCH (mv_params.h MV_PATCH_INIT)",
              "export const PATCH_INIT = " + json.dumps(vals, separators=(",", ":")) + ";", ""]
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(lines), newline="\n")
    print(f"{OUT.relative_to(ROOT)}: {len(out)} parameters")


if __name__ == "__main__":
    main()
