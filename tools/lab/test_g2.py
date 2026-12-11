# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G2: checks for generate.py.

    python tools/lab/test_g2.py                 # 1-2: no engine, no model
    python tools/lab/test_g2.py .lab            # and 3: a short run on the real database (stub encoder; needs the
                                                #  engine build and the cma package)

  1 knobs (J2, G2b): the words' parameters only (filter and tone without such words), at most MAX_KNOBS, never
    pitch; continuous one-byte outside LEVEL / fixed; a hard-tag byte at 0 stays put; one asked for keeps a floor of 1
  2 to_patch / renamed: the 0..1 mapping lands on the range ends; the name keeps 16 characters and ends " G2"
  3 end to end: every start gets a result; a result never scores below its start; only knob bytes change
    (waves, filter type, effect types are the start's); the bank holds start, result, ... in order
"""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "match"))
import generate as G  # noqa: E402
import search as S  # noqa: E402
from engine import KIND_CONT, KIND_ENUM, GROUP_FIXED  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1 knobs, on a hand-made parameter list
def prm(key, off, kind=KIND_CONT, group="G2", lo=0, hi=127, size=1):
    return {"key": key, "offset": off, "kind": kind, "group": group, "min": lo, "max": hi, "size": size}


params = [prm("CUTOFF", 40), prm("TONE_TREBLE", 60), prm("RESO", 41), prm("FENV_DEPTH", 43), prm("TONE_BASS", 59),
          prm("OSC2_RANGE", 35, group="G1"), prm("WAVE", 30, KIND_ENUM), prm("AMP_LEVEL", 57, group="LEVEL"),
          prm("FIXED", 45, group=GROUP_FIXED), prm("MFX_LEVEL", G.D.MFX_LEVEL), prm("DLY_LEVEL", G.D.DLY_LEVEL),
          prm("DLY_TIME", 64), prm("DLY_FBK", 65)]
start = bytearray(248)
start[40], start[G.D.MFX_LEVEL], start[G.D.DLY_LEVEL] = 64, 50, 0
keys = lambda text: [k.key for k in G.knobs(params, bytes(start), S.parse(text))]       # noqa: E731
check(keys("pad") == ["CUTOFF", "TONE_TREBLE", "RESO", "FENV_DEPTH", "TONE_BASS"],
      f"knobs: no soft words -> filter and tone ({keys('pad')})")
k2 = G.knobs(params, bytes(start), S.parse("bright pad with chorus"))
check([k.key for k in k2] == ["MFX_LEVEL", "CUTOFF", "TONE_TREBLE", "FENV_DEPTH", "RESO"],
      f"knobs: the words' parameters, first choices first ({[k.key for k in k2]})")
check(k2[0].lo == 1, "knobs: the chorus level asked for keeps a floor of 1")
check(keys("pad with echo") == ["DLY_TIME", "DLY_FBK"], f"knobs: a delay level at 0 stays 0 ({keys('pad with echo')})")
many = G.chosen(S.parse("bright evolving plucky wobbly fat pad with echo"))
check(len(many) == G.MAX_KNOBS, f"chosen: at most {G.MAX_KNOBS} ({many})")
every = {k for ks in G.WORD_KNOBS.values() for k in ks} | set(G.FILTER_TONE)
check(not every & G.PITCH_LOCK, "chosen: no word ever moves pitch")

# 2 mapping and name
kk = [G.Knob("A", 10, 0, 127), G.Knob("B", 11, 1, 100)]
p = G.to_patch(bytes(248), kk, np.array([1.2, -0.3]))
check(p[10] == 127 and p[11] == 1, "to_patch: clipped to the range ends (floor 1 kept)")
nm = G.renamed(b"Very Long Name 1" + bytes(232))
check(len(nm) == 248 and nm[:16] == b"Very Long Nam G2", f"renamed: {nm[:16]!r}")
check(G.renamed(b"Pad" + b" " * 13 + bytes(232))[:16] == b"Pad G2          ", "renamed: short name padded")

# 3 end to end
if len(sys.argv) > 1:
    lab = Path(sys.argv[1])
    from engine_mvance import MvanceEngine
    s = S.Searcher(lab / "lab.db", lab / "takes.db", lab / "reports/probe-tags.json", lab / "models/none.pt", "stub")
    e = MvanceEngine()
    G.STEPS = 24
    q, pairs = G.Generator(s, e, lab / "models/probe.npz").run("bright pad with chorus", seeds=2, steps=24,
                                                               log=lambda m: print("     " + m))
    check(len(pairs) == 2, "e2e: a result per start")
    check(all(x["result"]["score"] - G.STAY * x["result"]["stay"] >= x["start"]["score"] - 1e-9 for x in pairs),
          "e2e: no result below its start")
    params = {pp["offset"]: pp for pp in e.params()}
    for x in pairs:
        a, b = x["start"]["patch"], x["result"]["patch"]
        diff = [i for i in range(16, 248) if a[i] != b[i]]
        ok = all(params.get(i, {}).get("kind") == KIND_CONT for i in diff)
        pitch = [pp["offset"] for pp in params.values() if pp["key"] in G.PITCH_LOCK]
        check(ok and len(diff) <= G.MAX_KNOBS and all(a[i] == b[i] for i in (30, 33, 39, 61))
              and all(a[i] == b[i] for i in pitch),
              f"e2e: {x['start']['name']}: {len(x['changes'])} parameters changed, all continuous; structure and pitch "
              f"kept; {'improved' if x['improved'] else 'start kept'}")
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        out = G.write_generated(q, pairs, Path(tmp), e, audio=False)
        syx = (Path(tmp) / "results.syx").read_bytes()
        check(len(out["pairs"]) == 2 and syx.count(b"\xf0") >= 4, "e2e: bank holds start + result per pair")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
