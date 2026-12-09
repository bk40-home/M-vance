# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP2 acceptance: the dead-parameter rules (dead.py) hold when the engine plays the patches.

    python tools/lab/test_wp2.py .lab/corpus/Soundsets [--max-groups N] [--perturb N]

Part 1, the corpus: for every D2 group that joins two or more different D1 sounds, two of its sounds are rendered on the M-vance
host engine (tools/match/engine_mvance.py) and compared. Probes: note 48 at velocity 100 and note 72 at
velocity 40, each held 1.5 s and then released, 2.5 s in all. A pair PASSES when the difference is at most
TOL_REL of the signal (RMS). If a pair fails, the bytes that differ and the rules that fired are printed, so
the wrong rule can be found. Nothing is relaxed to make a test pass.

Part 2, perturbation (the stronger test, as the corpus has few such groups): N patches are drawn at random
(fixed seed). In each, every byte dead.py calls dead is set to a random value, within the parameter's range.
The patch must sound the same as before.

A JP-8000 patch (239 bytes) is completed the way the firmware completes it (jp_corpus.playable).
Exit code 0 when every pair passes.
"""
from __future__ import annotations

import argparse
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import jp_corpus as J  # noqa: E402
from engine_mvance import MvanceEngine, load_params  # noqa: E402

TOL_REL = 1e-3              # RMS of the difference / RMS of the signal: at or below this, the same sound
PROBES = ((48, 100), (72, 40))
GATE_MS, TOTAL_MS = 1500, 2500


def render(e: MvanceEngine, patch: bytes) -> np.ndarray:
    return np.concatenate([e.render(patch, n, v, GATE_MS, TOTAL_MS) for n, v in PROBES])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path)
    ap.add_argument("--max-groups", type=int, default=0, help="test at most this many groups (0: all)")
    ap.add_argument("--perturb", type=int, default=300, help="patches for part 2 (0: skip)")
    ap.add_argument("--seed", type=int, default=9122026)
    args = ap.parse_args()
    params = load_params()
    pats = [p for p in J.all_patches(J.read_tree(args.root))
            if p.model != "partial" and not p.holes and not J.out_of_range(p, params)]   # (see dead.py)
    ref = J.init_reference(pats)
    groups = defaultdict(dict)                      # D2 -> {D1: patch}
    for p in pats:
        groups[D.sha_dead(p.data)].setdefault(p.sha_sound(), p)
    joined = [g for g in groups.values() if len(g) > 1]
    if args.max_groups:
        joined = joined[:args.max_groups]
    e = MvanceEngine()
    init = bytes(e.init_patch())
    ok = bad = 0
    silent = 0
    for g in joined:
        a, b = list(g.values())[:2]
        ra, rb = render(e, J.playable(a.data, init)), render(e, J.playable(b.data, init))
        sig = float(np.sqrt(np.mean(ra ** 2)))
        diff = float(np.sqrt(np.mean((ra - rb) ** 2)))
        if sig == 0.0:
            silent += 1
        if diff <= TOL_REL * max(sig, 1e-9):
            ok += 1
            continue
        bad += 1
        live = [i for i in range(J.NAME_BYTES, min(len(a.data), len(b.data))) if a.data[i] != b.data[i]]
        print(f"FAIL {a.name!r} vs {b.name!r}: diff/sig {diff / max(sig, 1e-9):.4f}; bytes {live[:12]}; "
              f"rules {D.dead_bytes(a.data)[1]}{' (INIT)' if J.is_init(a, ref) else ''}")
    print(f"test_wp2 part 1: {len(joined)} D2 groups joining different D1 sounds; {ok} pairs sound the same, "
          f"{bad} differ; {silent} silent references")
    bad2, ok2, fired_n = perturb(e, init, pats, args.perturb, args.seed)
    print(f"test_wp2 part 2: {ok2} perturbed patches sound the same, {bad2} differ; rules exercised: "
          + ", ".join(f"{k} {v}" for k, v in sorted(fired_n.items())))
    return 0 if bad == 0 and bad2 == 0 and ok + ok2 > 0 else 1


def perturb(e: MvanceEngine, init: bytes, pats, n: int, seed: int):
    """Part 2: randomise every dead byte of n random patches; each must render the same."""
    rng = np.random.default_rng(seed)
    rng_max = {q["offset"]: q["max"] for q in load_params() if q.get("size", 1) == 1}
    morph_hi = {o for _, c, v in D.MORPH for o in (c, v)}
    ok = bad = 0
    fired_n: dict = defaultdict(int)
    for k in rng.choice(len(pats), size=min(n, len(pats)), replace=False):
        p = pats[int(k)]
        base = J.playable(p.data, init)
        dead, fired = D.dead_bytes(base)
        if not dead:
            continue
        for f in fired:
            fired_n[f] += 1
        q = bytearray(base)
        for i in dead:
            if i in morph_hi:                      # a morph offset pair: any 0..254
                v = int(rng.integers(0, 255))
                q[i], q[i + 1] = v >> 7, v & 127
            elif i - 1 not in morph_hi:
                q[i] = int(rng.integers(0, rng_max.get(i, 127) + 1))
        ra, rb = render(e, base), render(e, bytes(q))
        sig = float(np.sqrt(np.mean(ra ** 2)))
        diff = float(np.sqrt(np.mean((ra - rb) ** 2)))
        if diff <= TOL_REL * max(sig, 1e-9):
            ok += 1
        else:
            bad += 1
            changed = [i for i in sorted(dead) if base[i] != q[i]]
            print(f"FAIL perturb {p.name!r} ({p.source}): diff/sig {diff / max(sig, 1e-9):.4f}; rules {fired}; "
                  f"changed {changed[:16]}")
    return bad, ok, fired_n


if __name__ == "__main__":
    sys.exit(main())
