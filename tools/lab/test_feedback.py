# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab step 2 + V1 + V2: checks for vocab.py, controls.from_text and feedback.py (no model, engine or corpus).

    python tools/lab/test_feedback.py

  1 vocab.read: longest phrase first; "no" turns a switch word off; unknown words returned; Kris's own word replaces
    a built-in one; combine averages sliders, his words win
  2 controls.from_text: "lush bright strings" -> strings, brightness, width, chorus...; words listed with what they set
  3 feedback store: a rating is kept, a re-rating replaces it, rating 0 with no nudges removes it
  4 tune_words: a nudge moves each word of the description that sets that attribute, saved as his own word
  5 Preference: no model before MIN_RATINGS; on ratings that follow brightness it learns (leave-one-out accuracy
    above guessing), turns on, and scores a bright sound above a dark one
"""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import controls as C  # noqa: E402
import feedback as F  # noqa: E402
import vocab as V  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1
found, unk = V.read("a slow attack pad, no chorus, gnarly")
ph = [p for p, _, _ in found]
check(ph == ["slow attack", "pad", "no chorus"] and unk == ["gnarly"], f"read: phrases {ph}, unknown {unk}")
check(found[2][1]["switches"] == {"chorus": False}, "read: 'no chorus' turns chorus off")
mine = {"lush": {"category": None, "sliders": {"width": 0.6}, "switches": {}}}
f2, _ = V.read("lush wide", mine)
cat, sl, sw = V.combine(f2)
check(f2[0][2] == "mine" and sl["width"] == 0.6 and sw == {}, f"own word replaces built-in, and wins ({sl})")
f3, _ = V.read("bright glassy")
check(abs(V.combine(f3)[1]["brightness"] - 0.825) < 1e-9, "combine: two words on one slider are averaged")

# 2
c = C.from_text("lush bright strings")
check(c.category == "strings" and c.sliders["brightness"] == 0.8 and c.sliders["width"] == 0.85
      and c.switches["chorus"] is True and not c.unknown, f"from_text: lush bright strings -> {c.set_sliders()}")
check([w["phrase"] for w in c.words] == ["lush", "bright", "strings"] and c.words[1]["sets"] == {"brightness": 0.8},
      "from_text: each word listed with what it sets")

# 3
with tempfile.TemporaryDirectory() as tmp:
    db = F.connect(Path(tmp) / "fb.db")
    row = {"name": "X", "patch": "00", "attributes": {"brightness": 0.7}}
    F.record(db, "r1", 0, row, c.to_json(), "create", 1, [], np.ones(4))
    F.record(db, "r1", 0, row, c.to_json(), "create", -1, ["brighter"], None)
    rs = F.ratings(db)
    check(len(rs) == 1 and rs[0]["rating"] == -1 and rs[0]["nudges"] == ["brighter"], "store: a re-rating replaces")
    F.record(db, "r1", 0, row, c.to_json(), "create", 0, [], None)
    check(F.ratings(db) == [], "store: rating 0 with no nudges removes it")

# 4
user = {}
ctl = C.from_text("lush bright strings").to_json()
ch = F.tune_words(user, ctl, ["brighter", "wider"])
check(user["bright"]["sliders"]["brightness"] == 0.85 and user["lush"]["sliders"]["width"] == 0.9
      and "strings" not in user, f"tune_words: {ch}")
check(user["lush"]["switches"] == {"chorus": True}, "tune_words: a copied word keeps its switches")

# 5
rng = np.random.default_rng(3)
pref = F.Preference(None)
rows = []
for i in range(30):
    b = float(rng.random())
    rows.append({"rating": 1 if b > 0.5 else -1, "attributes": {"brightness": b, "width": float(rng.random())},
                 "controls": {}, "clap": None})
st = pref.fit(rows[:8])
check(not st["active"] and st["accuracy"] is None, f"preference: not before {F.MIN_RATINGS} ratings ({st['message']})")
st = pref.fit(rows)
check(st["active"] and st["accuracy"] > st["baseline"] + F.MIN_LIFT, f"preference: learns ({st['message']})")
hi = pref.score({"brightness": 0.9}, {}, None)
lo = pref.score({"brightness": 0.1}, {}, None)
check(hi > 0.5 > lo, f"preference: bright {hi:.2f} above dark {lo:.2f}")
import json  # noqa: E402
try:
    json.dumps(pref.status())
    check(True, "preference: status() is plain JSON (the page reads it)")
except TypeError as e:
    check(False, f"preference: status() is plain JSON ({e})")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
