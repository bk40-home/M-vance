# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G0 acceptance: names, rules, the CLAP plumbing (stub encoder), the labelling page, the scoring.

    python tools/lab/test_g0.py [--db .lab/lab.db] [--takes .lab/takes.db] [--label .lab/label]

Run tags.py and label.py first. CLAP itself is not tested here (it runs in WSL: embed.py); its plumbing is, with
embed.py's stub encoder on copies of the databases. Checks:
  1. Names: known answers (NAME_CASES).
  2. Rules agree with the bytes on every sound: effects (MULTI-FX / DELAY LEVEL and type), supersaw, mono, glide.
  3. Plumbing, stub encoder, 30 sounds: 30 embeddings of 512 numbers, unit length; a second run embeds none
     (resume); the clap tag scores of each sound and axis add up to 1; a text query returns n sounds in order.
  4. The page: one card per sampled sound, each with its audio file, a category chooser holding every category
     and "unsure", and one box per non-category tag; half the sample has a name category.
  5. Scoring: labels that accept every proposal score the name at 100 % and every rule tag at 100 % precision.
Exit code 0 when all pass.
"""
from __future__ import annotations

import argparse
import re
import shutil
import sqlite3
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import embed as E  # noqa: E402
import label as LB  # noqa: E402
import tags as T  # noqa: E402

NAME_CASES = {
    "LD Amsterdam": "lead", "PD SUPERPAD   AZ": "pad", "BA Dubstep Bass": "bass", "Rich Strings   L": "strings",
    "Air E.P.": "keys", "DST Kubik PD": "pad", "Rabbit Brass": "brass", "PLK Trance": "pluck", "Kick 909": "perc",
    "Space Choir": "vox", "Glass Bells": "bell", "ARP<>JUNO": "arp", "Laser FX": "fx", "Big Stab": "stab",
    "INIT PATCH": None, "Zieh-Harmonica": None, "Creamy": None, "DimensionStrings": None,
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--label", type=Path, default=Path(".lab/label"))
    args = ap.parse_args()
    fails = []
    lab = sqlite3.connect(args.db)

    # 1. names
    wrong = [(n, want, dict(T.name_tags(n)).get("category")) for n, want in NAME_CASES.items()
             if dict(T.name_tags(n)).get("category") != want]
    for n, want, got in wrong:
        print(f"  name {n!r}: want {want}, got {got}")
    if wrong:
        fails.append(f"names: {len(wrong)} of {len(NAME_CASES)} wrong")

    # 2. rules against the bytes
    rules = {}
    for s, ax, t in lab.execute("SELECT sha_sound, axis, tag FROM tag WHERE source = 'rules'"):
        rules.setdefault(s, set()).add(f"{ax}:{t}")
    bad = 0
    for s, b in lab.execute("SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
                            " WHERE NOT s.is_init AND NOT s.broken"):
        r = rules.get(s, set())
        mfx = None if b[62] == 0 else ("chorus" if b[61] <= 3 else "flanger" if b[61] <= 6 else "phaser")
        want = {"effects:delay": b[66] > 0, "voice:supersaw": b[30] == 0, "voice:mono": b[71] > 0,
                "voice:glide": b[69] > 0}
        for k in ("chorus", "flanger", "phaser"):
            want[f"effects:{k}"] = mfx == k
        bad += sum(1 for k, v in want.items() if (k in r) != v)
    if bad:
        fails.append(f"rules: {bad} byte tags disagree with the bytes")

    # 3. plumbing with the stub encoder, on copies
    with tempfile.TemporaryDirectory() as t:
        db, tk = Path(t) / "lab.db", Path(t) / "takes.db"
        shutil.copy(args.db, db)
        shutil.copy(args.takes, tk)
        lab2, tk2 = sqlite3.connect(db), sqlite3.connect(tk)
        enc = E.Stub()
        n1 = E.embed_audio(lab2, tk2, enc, limit=30, log=lambda *_: None)
        n2 = E.embed_audio(lab2, tk2, enc, limit=30, log=lambda *_: None)   # (the next 30: resume works by hash)
        have = tk2.execute("SELECT COUNT(*) FROM clap WHERE model = 'stub'").fetchone()[0]
        vecs = [np.frombuffer(v, dtype=np.float32) for (v,) in tk2.execute("SELECT vec FROM clap")]
        E.write_tags(lab2, tk2, enc, E.embed_text(tk2, enc))
        sums = [x for (x,) in lab2.execute("SELECT SUM(score) FROM tag WHERE source = 'clap'"
                                           " GROUP BY sha_sound, axis")]
        q = E.query(lab2, tk2, enc, "dark evolving pad", 7)
        ok = (n1 == 30 and n2 == 30 and have == 60 and all(len(v) == E.DIM for v in vecs)
              and all(abs(float(np.linalg.norm(v)) - 1) < 1e-4 for v in vecs)
              and sums and all(abs(x - 1) < 1e-3 for x in sums)
              and len(q) == 7 and all(q[i][0] >= q[i + 1][0] for i in range(6)))
        print(f"  plumbing (stub): embedded {n1} + {n2} (resume), {have} stored, "
              f"{len(sums)} axis sums, query {len(q)}")
        if not ok:
            fails.append("plumbing: embed / resume / tags / query wrong")

    # 4. the page
    pick = LB.sample(lab, args.takes, 200)
    page = (args.label / "label.html").read_text(encoding="utf-8")
    cards = re.findall(r'<div class="card" data-id="([0-9a-f]+)"', page)
    n_boxes = sum(len(ts) for ax, ts in T.VOCAB.items() if ax != "category")
    named = {s for (s,) in lab.execute("SELECT DISTINCT sha_sound FROM tag WHERE source = 'name' AND"
                                       " axis = 'category'")}
    blocks = page.split('<div class="card" data-id="')[1:]
    bad_card = sum(1 for b in blocks if b.count("type='checkbox'") != n_boxes
                   or b.count("<option") != len(T.VOCAB["category"]) + 1)
    missing = [s for s in cards if not (args.label / "audio" / f"{s}.mp3").exists()]
    if cards != pick or bad_card or missing or sum(s in named for s in pick) != len(pick) // 2:
        fails.append(f"page: {len(cards)} cards for {len(pick)} sampled, {bad_card} incomplete, "
                     f"{len(missing)} without audio")

    # 5. scoring: accept every proposal
    labels = {}
    for s in pick:
        p = LB.proposals(lab, s)
        cat = (p["name"]["category"] or ["unsure"])[0]
        tags = [f"{ax}:{t}" for src in ("rules", "name") for ax, ts in p[src].items() if ax != "category" for t in ts]
        labels[s] = {"category": cat, "tags": tags, "done": True}
    with tempfile.TemporaryDirectory() as t:
        md = LB.score(lab, labels, Path(t))
    name_row = re.search(r"\| name \| (\d+) \| (\d+) \((\d+) %\)", md)
    precs = re.findall(r"\| \w+:[\w ]+ \| \d+ \| (\d+) % \|", md)
    if not name_row or name_row.group(3) != "100" or not precs or any(p != "100" for p in precs):
        fails.append("scoring: accepting every proposal does not score 100 %")

    for f in fails:
        print("FAIL", f)
    print(f"test_g0: {'all pass' if not fails else f'{len(fails)} failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
