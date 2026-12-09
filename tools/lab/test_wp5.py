# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP5 acceptance: the families follow their rule, and family members sound alike.

    python tools/lab/test_wp5.py [--db .lab/lab.db] [--takes .lab/takes.db] [--k 8]

Run families.py first (with the same --k). Checks:
  1. Coverage: every sound that is neither INIT nor broken is in exactly one family.
  2. Trees: each family has one root (its row has no parent and is the family's root; or the INIT node, which
     has no row: its tweaks have parent and root INIT at depth 1), every parent in the same family,
     depth = parent's depth + 1, no cycles.
  3. Edges: every tree edge joins two sounds of the same structure that differ in at most k live parameters (an
     edge from INIT: at most k, any structure); the stored count matches a recount, and the written diff lists
     exactly those parameters, with the parent's and the child's values. No edge joins two tweaks of INIT.
  4. Families are complete: every pair that meets the rule (recomputed here) is inside one family, and every
     sound within k of INIT is in INIT's family.
  5. Root: INIT if the family holds it; else a factory sound if the family has one; and no member of the root's
     kind (factory or not) has more copies than the root.
  6. Audio: the median WP3 distance along family edges is below the median for random pairs of the same
     structure in different families (ratio < 1: relatives sound closer than strangers). The ratio is printed.
Exit code 0 when all pass.
"""
from __future__ import annotations

import argparse
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import families as W  # noqa: E402
from engine_mvance import load_params  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--k", type=int, default=W.K_DEFAULT)
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    fails = []
    pv = W.ParamView(load_params())
    sounds = {s: (d, c) for s, d, c in lab.execute(
        "SELECT s.sha_sound, p.data, s.copies FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " WHERE NOT s.is_init AND NOT s.broken")}
    masked = {s: D.mask(d)[0] for s, (d, _) in sounds.items()}
    vals = {s: pv.values(m) for s, m in masked.items()}
    struct = {s: W.structure(m) for s, m in masked.items()}
    fam = list(lab.execute("SELECT sha_sound, family, root, parent, depth, n_diff, diff FROM family"))
    by = {r[0]: r for r in fam}
    init_v = W.init_values(lab, pv)
    vals[W.INIT_KEY] = init_v
    d_init = {s: int((v != init_v).sum()) for s, v in vals.items() if s != W.INIT_KEY}
    factory = W.factory_sounds(lab)

    # 1. coverage
    if set(by) != set(sounds) or len(fam) != len(by):
        fails.append(f"coverage: {len(set(sounds) - set(by))} sounds missing, {len(set(by) - set(sounds))} extra, "
                     f"{len(fam) - len(by)} duplicated")

    # 2. trees
    members = defaultdict(list)
    for r in fam:
        members[r[1]].append(r)
    bad_tree = 0
    for f, rows in members.items():
        roots = [r for r in rows if r[3] is None]
        root = W.INIT_KEY if not roots else roots[0][0]
        if len(roots) > 1 or (not roots and rows[0][2] != W.INIT_KEY) or any(r[2] != root for r in rows):
            bad_tree += 1
            continue
        for r in rows:
            seen, x = set(), r
            while x[3] is not None and x[0] not in seen:   # walk to the root
                seen.add(x[0])
                if x[3] == W.INIT_KEY:                     # (INIT: the virtual root, depth 0)
                    if x[4] != 1:
                        bad_tree += 1
                    x = (W.INIT_KEY, f, root, None, 0)
                    break
                p = by.get(x[3])
                if p is None or p[1] != f or x[4] != p[4] + 1:
                    bad_tree += 1
                    break
                x = p
            if x[0] != root:
                bad_tree += 1
    if bad_tree:
        fails.append(f"trees: {bad_tree} broken links or roots")

    # 3. tree edges follow the rule, and their diffs are exact
    bad_edge = 0
    for s, f, root, par, dep, nd, diff in fam:
        if par is None:
            continue
        a, b = vals[par], vals[s]
        dif = np.nonzero(a != b)[0]
        want = ", ".join(f"{pv.label[i]} {int(a[i])}->{int(b[i])}" for i in dif)
        same = par == W.INIT_KEY or struct[s] == struct[par]
        both_tweaks = par != W.INIT_KEY and d_init[s] <= args.k and d_init[par] <= args.k
        if not same or both_tweaks or len(dif) > args.k or len(dif) != nd or diff != want:
            bad_edge += 1
    if bad_edge:
        fails.append(f"edges: {bad_edge} tree edges break the rule or misstate their diff")

    # 4. complete: every rule pair is inside one family
    buckets = defaultdict(list)
    for s, st in struct.items():
        buckets[st].append(s)
    split = 0
    for lst in buckets.values():
        if len(lst) < 2:
            continue
        v = np.stack([vals[s] for s in lst])
        for i, j, _, _ in W.edges_in(v, pv.span, args.k):
            if by[lst[i]][1] != by[lst[j]][1]:
                split += 1
    init_fams = {r[1] for r in fam if r[2] == W.INIT_KEY}
    stray = sum(1 for s, d in d_init.items() if d <= args.k and by[s][1] not in init_fams)
    if split or stray or len(init_fams) > 1:
        fails.append(f"complete: {split} rule pairs in different families; {stray} tweaks of INIT outside its family")

    # 5. root has the most copies
    bad_root = 0
    for f, rows in members.items():
        root = rows[0][2]
        if root == W.INIT_KEY:
            continue
        fac = [r[0] for r in rows if r[0] in factory]
        if fac and root not in factory:
            bad_root += 1
            continue
        kind = fac if fac else [r[0] for r in rows]
        if max(sounds[s][1] for s in kind) > sounds[root][1]:
            bad_root += 1
    if bad_root:
        fails.append(f"root: {bad_root} families have a member with more copies than the root")

    # 6. audio
    a = W.audio_check(lab, args.takes)
    if a is None:
        fails.append("audio: no WP3 takes to check against (run describe.py)")
    else:
        ratio = a["edge_median"] / a["random_median"]
        print(f"  audio: edge median {a['edge_median']:.3f}, random median {a['random_median']:.3f}, ratio {ratio:.2f}")
        if not ratio < 1.0:
            fails.append(f"audio: family edges are not closer than strangers (ratio {ratio:.2f})")

    for f in fails:
        print("FAIL", f)
    print(f"test_wp5: {len(by)} sounds, {len(members)} families, k = {args.k}; "
          f"{'all pass' if not fails else f'{len(fails)} failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
