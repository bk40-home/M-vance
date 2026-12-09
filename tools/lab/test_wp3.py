# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP3 acceptance: every sound is described, the descriptions repeat, and they track the bytes.

    python tools/lab/test_wp3.py [--db .lab/lab.db] [--takes .lab/takes.db]

Run store.py and describe.py first. Checks:
  1. Coverage: every sound that is not INIT and not broken has its three takes; every non-silent take has a
     vector of the layout's length.
  2. Repeatable: 20 sounds drawn at random (fixed seed) are rendered and described again; the vectors must be
     identical to the stored ones.
  3. The descriptions follow the patch bytes (Spearman rank correlation at note 60, over all sounds; a
     known-answer test of the analysis, not of the engine). Each must reach MIN_RHO:
       AMP ENV ATTACK (byte 54)   vs  amp_env.attack_s
       AMP ENV RELEASE (byte 57)  vs  release_s        (sounds still sounding at key-up, held_db > -20, with
                                                       the delay off: only there can the release be heard)
       CUTOFF (byte 41)           vs  brightness_st    (LPF patches with the filter envelope and LFOs off)
     History: the first run (9 Dec 2026) also checked analyse.py's release_tau_s (rho 0.11) and echo found
     against DELAY LEVEL (rho 0.10). Both measures failed, not the engine: release_tau_s sat at its 30 s cap
     in 38 % of takes, and echoes were found in 3 % of percussive patches with the delay up. describe.py
     now measures release_s directly and no longer reports echoes; the population for the release check
     is the one where a release exists.
Exit code 0 when all pass. The correlations are printed either way.
"""
from __future__ import annotations

import argparse
import json
import sqlite3
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import describe as W  # noqa: E402
import jp_corpus as J  # noqa: E402
from engine_mvance import MvanceEngine  # noqa: E402

MIN_RHO = 0.5
N_REPEAT = 20


def spearman(a, b) -> float:
    """Rank correlation (average ranks for ties)."""
    def rank(x):
        x = np.asarray(x, dtype=float)
        order = np.argsort(x, kind="mergesort")
        r = np.empty(len(x))
        r[order] = np.arange(len(x))
        for v in np.unique(x):                      # ties share their mean rank
            m = x == v
            r[m] = r[m].mean()
        return r
    ra, rb = rank(a), rank(b)
    return float(np.corrcoef(ra, rb)[0, 1])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    args = ap.parse_args()
    lab, tk = sqlite3.connect(args.db), sqlite3.connect(args.takes)
    fails = []

    want = {sha: data for sha, data in lab.execute(
        "SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " WHERE NOT s.is_init AND NOT s.broken")}
    got = {}
    for sha, n, bad_vec in tk.execute(
            "SELECT sha_sound, COUNT(*), SUM(CASE WHEN NOT silent AND length(vec) != ? THEN 1 ELSE 0 END)"
            " FROM take GROUP BY sha_sound", (4 * W.VEC_LEN,)):
        got[sha] = (n, bad_vec)
    missing = [s for s in want if got.get(s, (0, 0))[0] != len(W.PROBES)]
    bad = sum(v[1] for v in got.values())
    if missing or bad:
        fails.append(f"coverage: {len(missing)} sounds without {len(W.PROBES)} takes, {bad} vectors of a wrong length")

    rng = np.random.default_rng(9122026)
    e = MvanceEngine()
    init = bytes(e.init_patch())
    keys = sorted(want)
    differ = 0
    for k in rng.choice(len(keys), size=min(N_REPEAT, len(keys)), replace=False):
        sha = keys[int(k)]
        for note, vel in W.PROBES:
            row = tk.execute("SELECT vec FROM take WHERE sha_sound = ? AND note = ? AND vel = ?", (sha, note, vel)).fetchone()
            _, vec = W.describe_take(e.render(J.playable(want[sha], init), note, vel, W.GATE_MS, W.TOTAL_MS), note)
            stored = None if row is None or row[0] is None else np.frombuffer(row[0], dtype=np.float32)
            if (vec is None) != (stored is None) or (vec is not None and not np.array_equal(vec, stored)):
                differ += 1
    if differ:
        fails.append(f"repeatable: {differ} of {N_REPEAT * len(W.PROBES)} takes differ when made again")

    att, rel, cut = ([], []), ([], []), ([], [])
    for sha, desc in tk.execute("SELECT sha_sound, desc FROM take WHERE note = 60 AND NOT silent"):
        if sha not in want:
            continue
        d, b = json.loads(desc), want[sha]
        att[0].append(b[54]); att[1].append(d["amp_env"]["attack_s"] or 0.0)
        if d["held_db"] > -20.0 and b[66] == 0 and (d["release_s"] is not None or d["release_long"]):
            rel[0].append(b[57]); rel[1].append(d["release_s"] if d["release_s"] is not None else 99.0)
        lpf_static = (b[39] == 2 and b[46] == 64 and b[44] == 64 and b[45] == 64 and b[42] < 64
                      and d["brightness_st"] is not None)
        if lpf_static:
            cut[0].append(b[41]); cut[1].append(d["brightness_st"])
    checks = [("AMP ATTACK vs attack_s", att), ("AMP RELEASE vs release_s (sounding at key-up)", rel),
              ("CUTOFF vs brightness (static LPF)", cut)]
    for name, (x, y) in checks:
        rho = spearman(x, y) if len(x) > 10 else float("nan")
        print(f"  {name}: rho {rho:.3f} over {len(x)} sounds")
        if not rho >= MIN_RHO:
            fails.append(f"tracks the bytes: {name} rho {rho:.3f} < {MIN_RHO}")
    for f in fails:
        print("FAIL", f)
    print(f"test_wp3: {len(want)} sounds, {len(got)} described; {'all pass' if not fails else f'{len(fails)} failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
