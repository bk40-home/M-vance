# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab controls (design refresh step 1): checks for controls.py and the sampler's `allow`.

    python tools/lab/test_controls.py            # 1-5 (6 needs PyTorch: run with the venv's python)

  1 from_text: words -> category, sliders, switches ("fat mono bass with glide, no delay")
  2 allowed: switches -> the values each parameter may take (mono, glide, delay, the MULTI-FX families)
  3 satisfies: a patch's bytes against the switches
  4 Attributes: percentiles from a small takes table; a new render's description lands between them; match()
  5 Controls JSON round trip, values clamped, unknown category dropped
  6 g3model.sample with allow: every sampled value is allowed (the empty-result bug, 10 Dec: "fat mono bass with
    glide" lost 64 of 64 candidates to filters after sampling)
"""
from __future__ import annotations

import json
import sqlite3
import sys
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent))
import controls as C  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1
c = C.from_text("fat mono bass with glide, no delay")
check(c.category == "bass" and c.sliders["width"] == 0.8 and c.switches["mono"] is True
      and c.switches["glide"] is True and c.switches["delay"] is False and c.switches["chorus"] is None,
      f"from_text: bass, width 0.8, mono + glide on, delay off ({c.category}, {c.set_sliders()}, "
      f"{ {k: v for k, v in c.switches.items() if v is not None} })")
c2 = C.from_text("dark plucky lead with slow attack")
check(c2.sliders["brightness"] == 0.2 and c2.sliders["decay"] == 0.15 and c2.sliders["attack"] == 0.85
      and c2.sliders["movement"] is None, f"from_text: dark, plucky, slow attack -> sliders {c2.set_sliders()}")

# 2
params = [{"offset": o, "min": 0, "max": mx} for o, mx in ((30, 6), (61, 12), (62, 127), (66, 127), (69, 1), (71, 1))]
lim = C.allowed(c, params)
check(lim[71] == {1} and lim[69] == {1} and lim[66] == {0} and 30 not in lim, f"allowed: mono / glide / delay ({lim})")
lim2 = C.allowed(C.from_text("pad with chorus"), params)
check(lim2[61] == set(range(4)) and lim2[62] == set(range(1, 128)), "allowed: chorus on -> chorus types, level > 0")
lim3 = C.allowed(C.from_text("pad, no chorus"), params)
check(lim3[61] == set(range(4, 13)) and 62 not in lim3, "allowed: no chorus -> the other MULTI-FX types")
lim4 = C.allowed(C.from_text("supersaw lead"), params)
check(lim4[30] == {0}, "allowed: supersaw -> OSC1 wave 0")

# 3
p = bytearray(248)
p[71], p[69], p[66] = 1, 1, 0
check(C.satisfies(bytes(p), c), "satisfies: mono + glide on, delay off")
p[66] = 40
check(not C.satisfies(bytes(p), c), "satisfies: delay on fails 'no delay'")

# 4
db = sqlite3.connect(":memory:")
db.execute("CREATE TABLE take (sha_sound TEXT, note INT, silent INT, desc TEXT)")
for i in range(101):
    d = {"brightness_st": float(i), "amp_env": {"attack_s": 0.0, "decay_tau_s": i / 100, "sustain": 0.5},
         "release_s": 0.1, "movement_db": i / 10, "lfo": {"depth": 0.0}, "stereo": {"side_mid_db": -10.0}}
    db.execute("INSERT INTO take VALUES (?, 60, 0, ?)", (f"s{i}", json.dumps(d)))
A = C.Attributes(db)
check(abs(A.of_sound("s80")[0] - 0.80) < 0.02 and abs(A.of_sound("s0")[1] - 0.5) < 1e-9,
      f"Attributes: s80 at the 80th percentile of brightness; ties (attack all 0) share the middle "
      f"({A.of_sound('s80')[0]:.3f}, {A.of_sound('s0')[1]:.3f})")
new = A.of_desc({"brightness_st": 49.5})
check(abs(new[0] - 0.5) < 0.02, f"Attributes: a new render between the 49th and 50th -> {new[0]:.3f}")
tgt = C.Controls(sliders={a: None for a in C.ATTRS})
tgt.sliders["brightness"] = 0.8
check(abs(C.match(A.of_sound("s80"), tgt) - 1.0) < 0.02 and abs(C.match(A.of_sound("s30"), tgt) - 0.5) < 0.02
      and C.match(A.of_sound("s30"), C.Controls()) is None, "match: on target 1, half a range off 0.5, no sliders None")

# 5
j = C.Controls.from_json({"text": "x", "category": "nonsense", "sliders": {"brightness": 1.7, "attack": None},
                          "switches": {"mono": True, "delay": False}})
check(j.category is None and j.sliders["brightness"] == 1.0 and j.switches["mono"] is True
      and C.Controls.from_json(j.to_json()).to_json() == j.to_json(), "Controls JSON: clamped, cleaned, round trip")

# 6
try:
    import torch
except ImportError:
    torch = None
    print("(no PyTorch: check 6 skipped)")
if torch is not None:
    import g3model as M
    torch.manual_seed(0)
    m = M.PatchModel([2, 2, 128, 13], cond_dim=8, d=32, layers=1, heads=2, ff=64)
    allow = torch.ones(4, M.MAX_V, dtype=torch.bool)
    allow[0] = False
    allow[0, 1] = True                                    # "mono on"
    allow[2] = False
    allow[2, 0] = True                                    # "no delay"
    allow[3] = False                                      # nothing allowed: falls back to the position's own range
    s = M.sample(m, torch.randn(8), 200, allow=allow, generator=torch.Generator().manual_seed(1))
    check(bool((s[:, 0] == 1).all() and (s[:, 2] == 0).all() and (s[:, 3] < 13).all()),
          "sample with allow: every row honours the switches (200 of 200)")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
