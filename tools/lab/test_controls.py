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

import numpy as np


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

# 7 structure (13 Dec): switches and pickers read from the bytes; words set them; similar_library
c7 = C.from_text("sync lead with x-mod, moog 24db, no ring")
check(c7.switches["sync"] is True and c7.switches["xmod"] is True and c7.switches["ring"] is False
      and c7.picks == {"osc1": None, "osc2": None, "filter": "MOOG", "slope": "-24dB/oct"},
      f"words: sync, x-mod, moog, 24db, no ring ({ {k: v for k, v in c7.switches.items() if v is not None} }, {c7.picks})")
params7 = [{"offset": o, "min": 0, "max": mx} for o, mx in ((21, 1), (22, 127), (30, 10), (33, 5), (34, 1), (39, 6),
                                                              (40, 1))]
lim7 = C.allowed(c7, params7)
check(lim7[34] == {1} and lim7[22] == set(range(1, 128)) and lim7[21] == {0} and lim7[39] == {4} and lim7[40] == {1},
      f"allowed: sync on, x-mod > 0, ring off, MOOG, -24 dB ({ {k: (sorted(v)[:3], len(v)) for k, v in lim7.items()} })")
p7 = bytearray(248)
p7[34], p7[22], p7[39], p7[40] = 1, 30, 4, 1
check(C.satisfies(bytes(p7), c7) and C.structure_ok(bytes(p7), c7), "satisfies / structure_ok: a matching patch")
p7[22] = 0
check(not C.satisfies(bytes(p7), c7) and not C.structure_ok(bytes(p7), c7), "satisfies: x-mod 0 fails 'x-mod'")
check(C.structure(bytes(239))["noise"] is False and C.byte_at(bytes(239), 243) == 0, "structure: a JP-8000 patch")
q7 = c7.query()
check("voice" not in q7.want and "voice" not in q7.avoid, "query: structure switches stay out of the tag filter")


class _X:                                             # a library sound, as search.Sound has it (the fields used)
    def __init__(self, data, family):
        self.data, self.family = data, family


class _S:
    pass


lib = _S()
rng7 = np.random.default_rng(7)
lib.sounds, claps = {}, {}
for i in range(40):
    d = bytearray(248)
    d[30], d[34], d[39] = (5 if i < 20 else 0), (1 if i % 2 else 0), 2
    lib.sounds[f"s{i}"] = _X(bytes(d), i)
    v = rng7.standard_normal(8)
    claps[f"s{i}"] = v / np.linalg.norm(v)
db7 = sqlite3.connect(":memory:")
db7.execute("CREATE TABLE take (sha_sound TEXT, note INT, silent INT, desc TEXT)")
for i in range(40):
    db7.execute("INSERT INTO take VALUES (?, 60, 0, ?)", (f"s{i}", json.dumps({"brightness_st": float(i)})))
A7 = C.Attributes(db7)
ref = bytearray(248)
ref[30], ref[34], ref[39] = 5, 1, 2                     # SAW, sync on, LPF: s1, s3, ... s19 are built the same
level, res7 = C.similar_library(lib, A7, bytes(ref), claps["s3"], {"brightness": 0.1}, 5, exclude=["s3"],
                                clap_of=claps.get)
same = all(r["sha"] in {f"s{i}" for i in range(1, 20, 2)} for r in res7)
check(same and len(res7) == 5 and "s3" not in [r["sha"] for r in res7],
      f"similar_library: 5 built the same (level: {level}), the reference itself left out")
level8, res8 = C.similar_library(lib, A7, bytes(ref), None, None, 30, clap_of=claps.get)
check(level8 != level and len(res8) == 30, f"similar_library: relaxes when too few match ({level8})")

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
