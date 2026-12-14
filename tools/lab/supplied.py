#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build docs/sim/bank/supplied.bin: Kris's favourite banks (.lab/favourites.json) as the bank generator's supplied
sources (the bank editor's Generate panel, docs/sim/bank/generate.js; Kris 14 Dec 2026, G2c: "rename on use or
rename all my sets, including all the inits").

    python tools/lab/supplied.py            (in the Patch Lab venv: needs `cryptography` and the library)

What goes in, per sound: its 248 patch bytes with the NAME BLANKED (the page names them "LD 001", "PD 014" ... by
kind: no original name ships, INIT PATCH ones included), its kind (lead / pad / bass / pluck / sync / fx: from the
library's category - its name, else the trained probe - as Patch Lab's bank rules, else the name's prefix), its
family (WP5: a reused or tweaked patch is one family) and a bank number (to spread sources across banks; no bank
names ship either).

The file: b"JTS1" + 12-byte nonce + AES-256-GCM(gzip(JSON)), key KEY below (the same in generate.js's loader).
This only keeps the data from being read casually: the page holds the key, so anyone who wants it can get it.
"""
from __future__ import annotations

import base64
import gzip
import json
import os
import re
import sqlite3
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))

KEY = bytes.fromhex("6a74383078305f737570706c6965645f6b65795f323032365f313231345f3031")   # 32 bytes
OUT = ROOT / "sim" / "bank" / "supplied.bin"          # (sim/build.sh copies it into docs/sim/bank/)

# the library's categories -> the generator's kinds (as the bank rules: arp -> sync, a lead with sync / x-mod -> sync)
CAT_KIND = {"lead": "lead", "brass": "lead", "vox": "lead", "pad": "pad", "strings": "pad", "bass": "bass",
            "pluck": "pluck", "keys": "pluck", "bell": "pluck", "stab": "pluck", "arp": "sync", "fx": "fx", "perc": "fx"}
NAME_KINDS = [  # (as generate.js kindOf: for a sound the library has no category for)
    (r"^(SQ|SEQ)\b|\b(SEQ|SEQUENCE|ARP)\b", "sync"), (r"^(LD|LEAD)\b|\bLEAD\b", "lead"),
    (r"^(PD|PAD|STR|ST|SY|SYN)\b|\b(PAD|STRINGS?|CHOIR|VOX|BRASS)\b", "pad"), (r"^(BA|BS|BASS)\b|\b(BASS|SUB)\b", "bass"),
    (r"^(PL|PLK|KY|KEY|BL|BEL)\b|\b(PLUCK|PIKES?|KEYS?|BELL|STAB|PIANO|ORGAN|HARP)\b", "pluck"),
    (r"^(FX|SFX|DR|PERC|PC)\b", "fx")]
SEQ_NAME = re.compile(r"\b(SQ|SEQ|SEQUENCE|ARP)\b", re.I)


def kind_of(patch: bytes, category, name: str) -> str:
    if category:
        k = CAT_KIND.get(category, "fx")
        if k == "lead" and SEQ_NAME.search(name or ""):
            k = "sync"
    else:
        k = next((k for rx, k in NAME_KINDS if re.search(rx, name or "", re.I)), "fx")
    if k == "lead" and (patch[34] == 1 or patch[22] > 0):
        k = "sync"
    return k


def main() -> int:
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM
    import favourites as FV
    import jp_corpus as J
    import search as S
    from engine_mvance import load_init_patch
    lab = ROOT / ".lab"
    fav = FV.load(lab / "favourites.json")
    if not fav["banks"]:
        print("no favourites: add banks on the Patch Lab page first")
        return 1
    s = S.Searcher(lab / "lab.db", lab / "takes.db", lab / "reports" / "probe-tags.json", lab / "models" / "none.pt",
                   "stub")
    con = sqlite3.connect(f"file:{lab / 'lab.db'}?mode=ro", uri=True)
    fam = dict(con.execute("SELECT sha_sound, family FROM family"))
    init = bytes(load_init_patch())
    sounds, kinds = [], {}
    for bi, b in enumerate(fav["banks"]):
        for x in b["sounds"]:
            p = bytearray(J.playable(bytes.fromhex(x["patch"]), init))
            sd = s.sounds.get(x["sha"])
            cat = sd and (sd.name_cat or (sd.probe_cats[0] if sd.probe_cats else None))
            k = kind_of(bytes(p), cat, x["name"])
            p[:16] = b" " * 16                                    # no names ship
            sounds.append({"k": k, "f": fam.get(x["sha"]), "b": bi, "p": base64.b64encode(bytes(p)).decode()})
            kinds[k] = kinds.get(k, 0) + 1
    body = gzip.compress(json.dumps({"v": 1, "sounds": sounds}, separators=(",", ":")).encode(), 9)
    nonce = os.urandom(12)
    OUT.write_bytes(b"JTS1" + nonce + AESGCM(KEY).encrypt(nonce, body, None))
    print(f"{len(sounds)} sounds from {len(fav['banks'])} banks -> {OUT} ({OUT.stat().st_size} bytes); kinds {kinds}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
