#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab F1: Kris's favourite banks (13 Dec 2026, "there are some commercial banks and free ones that are much
better"). A favourite bank is a .syx / .mid file he points at; its sounds are kept in .lab/favourites.json (local,
git-ignored with the rest of .lab: the banks are not ours to publish).

    python tools/lab/favourites.py add <file> [<file> ...] [--name "Bank name"]    add banks (a file each)
    python tools/lab/favourites.py list                                          what is kept
    python tools/lab/favourites.py remove "Bank name"

What a favourite is used for:
  - "favourites only" in Search and Similar: only these sounds are candidates (controls.search_library /
    similar_library, `only`)
  - Variations (F2, g3gen.Creator.vary): new patches made from one of them

The file, one entry per bank:
    {"banks": [{"name": "Alan Marcero - Trance Soundset A", "file": "Alan_Marcero_-_Trance_Soundset_A.mid",
                "added": "2026-12-13", "sounds": [{"sha": D1 sound hash, "name": shown name,
                                                   "kind": user | perf-upper | perf-lower, "patch": hex bytes}]}]}

Kept from a bank: every complete patch (not partial, no holes) that is not an INIT copy. A sound already kept by an
earlier bank is not kept twice. A performance part still called "INIT PATCH", or carrying a placeholder name that
many parts of the bank share (Dustons Vol 3: "JP AU/VST PLUGIN"), is shown as "<performance name> U" / "L". The patch bytes are kept so a favourite that is not in the library (a file the
library never read, or a copy the library rejected) can still be varied.
"""
from __future__ import annotations

import argparse
import json
import os
import sqlite3
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import jp_corpus as J  # noqa: E402

DEFAULT = HERE.parent.parent / ".lab" / "favourites.json"
GENERIC_PARTS = 3                   # a part name used by this many parts of a bank is a placeholder
MAX_BANK_BYTES = 2_000_000          # one bank file: a JP bank is 15..60 kB; anything this big is not one


# --------------------------------------------------------------------------------------------- file
def load(path: Path) -> dict:
    """The favourites (an empty store when the file is not there or unreadable)."""
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
        if isinstance(d, dict) and isinstance(d.get("banks"), list):
            return d
    except (OSError, ValueError):
        pass
    return {"banks": []}


def save(path: Path, fav: dict) -> None:
    """Atomic write (a half-written file would lose every bank)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(fav, indent=1), encoding="utf-8")
    os.replace(tmp, path)


# --------------------------------------------------------------------------------------------- queries
def shas(fav: dict) -> Set[str]:
    """Every favourite sound's D1 hash (the "favourites only" filter)."""
    return {s["sha"] for b in fav["banks"] for s in b["sounds"]}


def sounds(fav: dict) -> List[dict]:
    """Every favourite sound once, with its bank's name, in bank order."""
    out, seen = [], set()
    for b in fav["banks"]:
        for s in b["sounds"]:
            if s["sha"] not in seen:
                seen.add(s["sha"])
                out.append(dict(s, bank=b["name"]))
    return out


def find(fav: dict, sha: str) -> Optional[dict]:
    """One favourite sound by hash (with its bank's name), or None."""
    return next((s for s in sounds(fav) if s["sha"] == sha), None)


def summary(fav: dict) -> List[dict]:
    """For the page: each bank's name, file and sounds (hash and name only: no bytes)."""
    return [{"name": b["name"], "file": b.get("file", ""), "added": b.get("added", ""),
             "sounds": [{"sha": s["sha"], "name": s["name"]} for s in b["sounds"]]} for b in fav["banks"]]


# --------------------------------------------------------------------------------------------- adding
def library_init(lab_db: Optional[Path]) -> Dict[str, bool]:
    """sha -> is_init, from the library (lab.db), so INIT copies are judged as the library judged them."""
    if lab_db is None or not lab_db.exists():
        return {}
    con = sqlite3.connect(f"file:{lab_db}?mode=ro", uri=True)
    try:
        return {s: bool(i) for s, i in con.execute("SELECT sha_sound, is_init FROM sound")}
    finally:
        con.close()


def read_bank(data: bytes, filename: str, known_init: Dict[str, bool]) -> Tuple[List[dict], Dict[str, int]]:
    """A bank file's bytes -> (the sounds to keep, counts of what was left out and why)."""
    left = {"partial": 0, "init": 0, "repeat": 0}
    out: List[dict] = []
    seen: Set[str] = set()

    def take(p: J.Patch, shown: str) -> None:
        if p.model == "partial" or p.holes:
            left["partial"] += 1
            return
        sha = p.sha_sound()
        if sha in known_init:                       # the library's verdict (panel bytes against the INIT sound)
            init = known_init[sha]
        else:                                       # unknown to the library: a user patch still named INIT PATCH
            init = p.name.upper() == J.INIT_NAME and not shown
        if init:
            left["init"] += 1
            return
        if sha in seen:
            left["repeat"] += 1
            return
        seen.add(sha)
        out.append({"sha": sha, "name": shown or p.name or "(no name)", "kind": p.kind, "patch": p.data.hex()})

    reps = J.read_bytes(filename, data)
    # a part name many parts share is a placeholder ("INIT PATCH", "JP AU/VST PLUGIN"): those parts are shown by
    # their performance's name instead
    seen_names: Dict[str, int] = {}
    for rep in reps:
        for pf in rep.perfs:
            for part in (pf.upper, pf.lower):
                if part is not None:
                    seen_names[part.name.strip().upper()] = seen_names.get(part.name.strip().upper(), 0) + 1
    for rep in reps:
        for p in rep.patches:
            take(p, "")
        for pf in rep.perfs:
            for part, tag in ((pf.upper, "U"), (pf.lower, "L")):
                if part is None:
                    continue
                own = part.name.strip().upper()
                generic = not own or own == J.INIT_NAME or seen_names.get(own, 0) >= GENERIC_PARTS
                shown = " ".join(f"{pf.name} {tag}".split())          # (the name's padding squeezed out)
                take(part, shown if generic else "")
    return out, left


def add_bank(fav: dict, name: str, data: bytes, filename: str, known_init: Dict[str, bool]) -> dict:
    """Add (or replace, by name) one bank. Returns {"name", "kept", "left": {...}, "already": n}: `already` counts the
    sounds another bank already holds (kept there, not here)."""
    if len(data) > MAX_BANK_BYTES:
        raise ValueError(f"{filename}: {len(data)} bytes is too big for a JP bank")
    got, left = read_bank(data, filename, known_init)
    if not got:
        raise ValueError(f"{filename}: no JP-8000 / JP-8080 patches found in it")
    fav["banks"] = [b for b in fav["banks"] if b["name"] != name]
    elsewhere = shas(fav)
    keep = [s for s in got if s["sha"] not in elsewhere]
    fav["banks"].append({"name": name, "file": Path(filename).name, "added": time.strftime("%Y-%m-%d"),
                         "sounds": keep})
    return {"name": name, "kept": len(keep), "left": left, "already": len(got) - len(keep)}


def remove_bank(fav: dict, name: str) -> bool:
    n = len(fav["banks"])
    fav["banks"] = [b for b in fav["banks"] if b["name"] != name]
    return len(fav["banks"]) < n


def bank_name(filename: str) -> str:
    """A bank's default name from its file name: "Alan_Marcero_-_Trance_Soundset_A.mid" -> "Alan Marcero - Trance
    Soundset A"."""
    return Path(filename).stem.replace("_", " ").strip()[:80] or "bank"


# --------------------------------------------------------------------------------------------- command line
def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file", type=Path, default=DEFAULT, help="the favourites file (default: %(default)s)")
    ap.add_argument("--lab", type=Path, default=DEFAULT.parent / "lab.db", help="the library, for INIT copies")
    sub = ap.add_subparsers(dest="cmd", required=True)
    a_add = sub.add_parser("add")
    a_add.add_argument("files", nargs="+", type=Path)
    a_add.add_argument("--name", help="bank name (one file only; default: from the file name)")
    sub.add_parser("list")
    a_rm = sub.add_parser("remove")
    a_rm.add_argument("name")
    a = ap.parse_args()
    fav = load(a.file)
    if a.cmd == "add":
        known = library_init(a.lab)
        for f in a.files:
            try:
                r = add_bank(fav, a.name if (a.name and len(a.files) == 1) else bank_name(f.name),
                             f.read_bytes(), f.name, known)
            except (OSError, ValueError) as e:
                print(f"  skipped: {e}")
                continue
            left = ", ".join(f"{v} {k}" for k, v in r["left"].items() if v) or "none"
            print(f"  {r['name']}: {r['kept']} sounds kept ({r['already']} already in another bank; left out: {left})")
        save(a.file, fav)
    elif a.cmd == "remove":
        print("removed" if remove_bank(fav, a.name) else "no bank of that name")
        save(a.file, fav)
    for b in fav["banks"]:
        print(f"{len(b['sounds']):4}  {b['name']}  ({b.get('file', '')})")
    print(f"{len(shas(fav))} favourite sounds in {len(fav['banks'])} banks: {a.file}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
