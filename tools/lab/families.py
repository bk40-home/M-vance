# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP5: families. A family is one patch plus the tweaked copies made from it.

    python tools/lab/families.py [--db .lab/lab.db] [--takes .lab/takes.db] [--k 8] [--reports .lab/reports]

Run store.py first (and describe.py, for the audio check in the report). Every sound that is neither INIT nor
broken is taken in its D2 form (dead.py: bytes the patch cannot use are masked), read as its parameters
(load_params: 1- and 2-byte values), and compared with the others.

  Structure   OSC1 WAVE, OSC2 WAVE (masked: a silent OSC2 has none), FILTER TYPE, and the MULTI-FX family
              (chorus 0..3, flanger 4..6, phaser 7..11; none when its level is 0). Two sounds can only be related
              when their structure is the same (proposal decision 5a).
  Edge        same structure and at most K live parameters different (K = 8, decision 5a: re-tune after the
              first run). Only differences in parameters the patch uses count: masked bytes are equal.
  Family      a connected group of edges. A sound with no edge is a family of one.
  INIT        (Gate 1, Kris 9 Dec, G1 a) INIT itself is a node of the graph: a sound within K live parameters
              of INIT is a tweak of INIT and joins the family rooted at INIT. Two such sounds are not joined to
              each other directly: each was made from INIT, which is why they look alike, not from one another.
              INIT's bytes: the commonest panel among the patches named INIT PATCH (jp_corpus.init_reference).
  Root        the family's original, as far as the corpus can tell: INIT if the family holds it; else a factory
              sound (G2 a: one with a copy in a file .lab/factory.txt names); else the sound with the most copies
              in the files (a patch copied into many banks was there first); then the medoid (the smallest summed
              parameter distance to the rest of its family).
  Tree        from the root, the minimum spanning tree on the weighted parameter distance (each parameter's
              change as a fraction of its range, summed). Each edge is written as a readable diff:
              "CUTOFF 64->80, DLY_LEVEL 0->70" (parameter keys, tools/mvance-params.yaml).
  Link        (G3 a) each tree edge carries its audio distance (WP3 vectors at note 60, each dimension scaled by its
              spread over the corpus), shown as a link-strength mark: WEAK_LINK and above is as far apart as many
              unrelated pairs (Gate 1: the link Kris heard as "out", Zieh-Harmonica, is 1.24; strangers' median
              is 1.26). The mark is for reading; the rule does not use it (links in confirmed families reach 1.68).
The patch name is never evidence; it is shown for reading only.

Writes the table family(sha_sound, family, root, parent, depth, n_diff, distance, diff, factory, audio) into
lab.db (store.py drops it when it rebuilds), and .lab/reports/families.md / families.csv. INIT has no row of its
own: its tweaks have parent and root "INIT".
"""
from __future__ import annotations

import argparse
import csv
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
from engine_mvance import load_params  # noqa: E402

K_DEFAULT = 8               # live parameters: the most two related sounds may differ in (decision 5a)
INIT_KEY = "INIT"           # the INIT node's name in the family table (parent / root)
WEAK_LINK = 1.0             # audio distance: a link this far or more is marked weak (G3 a; see the module text)
FACTORY_FILE = Path(".lab/factory.txt")
FACTORY_DEFAULT = """# Patch Lab: files that hold factory (Roland default) patches, one pattern a line, matched against each file's
# path inside the sound-set folder (case ignored; * and ? as in a file name). A sound with a copy in one of these
# files is chosen as its family's root first (Gate 1, Kris 9 Dec, G2 a). Edit and run families.py again.
*Roland JP-8080 Patch Bank P*
*Roland JP-8080 Perf Bank P*
"""
BLOCK = 256                 # rows per block in the pairwise compare (memory: BLOCK x bucket x params int16)
MFX_FAMILY = (0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 2, 2)   # MULTI-FX TYPE -> chorus / flanger / phaser


def mask_index(off: int) -> Optional[int]:
    """Where patch byte `off` sits in dead.mask()'s output (bytes 16..238, then the JP-8080 extras)."""
    if D.NAME_END <= off < D.SOUND_END:
        return off - D.NAME_END
    if off in D.EXTRA:
        return D.SOUND_END - D.NAME_END + D.EXTRA.index(off)
    return None


class ParamView:
    """Masked patch bytes -> parameter values, for the parameters dead.mask() covers."""

    def __init__(self, params: List[dict]) -> None:
        self.p = [q for q in params if mask_index(q["offset"]) is not None]
        self.idx = [mask_index(q["offset"]) for q in self.p]
        self.two = [q.get("size", 1) == 2 for q in self.p]
        self.span = np.array([max(1, q["max"] - q["min"]) for q in self.p], dtype=np.float32)
        self.label = [q["key"] for q in self.p]    # (the parameter key: unique, e.g. DLY_LEVEL / MFX_LEVEL)

    def values(self, masked: bytes) -> np.ndarray:
        return np.array([(masked[i] << 7 | masked[i + 1]) if two else masked[i]
                         for i, two in zip(self.idx, self.two)], dtype=np.int16)


def structure(masked: bytes) -> tuple:
    """(OSC1 WAVE, OSC2 WAVE, FILTER TYPE, MULTI-FX family or -1)."""
    def at(off):
        return masked[mask_index(off)]
    mfx = at(D.MFX_TYPE)
    fam = MFX_FAMILY[mfx] if at(D.MFX_LEVEL) and mfx < len(MFX_FAMILY) else -1
    return at(D.OSC1_WAVE), at(D.OSC2_WAVE), at(39), fam


def edges_in(vals: np.ndarray, span: np.ndarray, k: int) -> List[Tuple[int, int, int, float]]:
    """Every pair (i < j) in one structure bucket with at most k different parameters:
    (i, j, parameters different, weighted distance)."""
    out = []
    n = len(vals)
    for a in range(0, n, BLOCK):
        blk = vals[a:a + BLOCK]
        diff = blk[:, None, :] != vals[None, :, :]               # (b, n, P)
        cnt = diff.sum(axis=2)
        ii, jj = np.nonzero(cnt <= k)
        for i, j in zip(ii, jj):
            gi = a + int(i)
            if gi < j:
                w = float((np.abs(vals[gi].astype(np.float32) - vals[j]) / span).sum())
                out.append((gi, int(j), int(cnt[i, j]), w))
    return out


def init_values(lab: sqlite3.Connection, pv: ParamView) -> np.ndarray:
    """INIT's parameter values (masked): the commonest panel among patches named INIT PATCH."""
    row = lab.execute("SELECT data FROM patch WHERE upper(name) = 'INIT PATCH' AND sha_panel = (SELECT sha_panel"
                      " FROM patch WHERE upper(name) = 'INIT PATCH' GROUP BY sha_panel ORDER BY COUNT(*) DESC,"
                      " sha_panel LIMIT 1) LIMIT 1").fetchone()
    return pv.values(D.mask(row[0])[0])


def factory_sounds(lab: sqlite3.Connection, patterns_file: Path = FACTORY_FILE) -> set:
    """Sounds with a copy in a file that .lab/factory.txt names (written with FACTORY_DEFAULT if missing)."""
    import fnmatch
    if not patterns_file.exists():
        patterns_file.parent.mkdir(parents=True, exist_ok=True)
        patterns_file.write_text(FACTORY_DEFAULT, encoding="utf-8")
    pats = [ln.strip().lower() for ln in patterns_file.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.lstrip().startswith("#")]
    files = {fid for fid, path in lab.execute("SELECT id, path FROM file")
             if any(fnmatch.fnmatch(path.replace("\\", "/").lower(), p) for p in pats)}
    return {s for s, fid in lab.execute("SELECT sha_sound, file_id FROM patch") if fid in files}


def build(lab: sqlite3.Connection, k: int):
    pv = ParamView(load_params())
    factory = factory_sounds(lab)
    rows = lab.execute("SELECT s.sha_sound, s.name, s.copies, p.data, f.path FROM sound s JOIN patch p ON"
                       " p.id = s.rep_patch_id JOIN file f ON f.id = p.file_id"
                       " WHERE NOT s.is_init AND NOT s.broken ORDER BY s.sha_sound").fetchall()
    sha = [r[0] for r in rows]
    vals = np.zeros((len(rows), len(pv.p)), dtype=np.int16)
    buckets: Dict[tuple, List[int]] = defaultdict(list)
    for n, r in enumerate(rows):
        m, _ = D.mask(r[3])
        vals[n] = pv.values(m)
        buckets[structure(m)].append(n)
    # INIT as a node (G1 a): the last index. Sounds within k of it are its tweaks; tweak-to-tweak edges are dropped
    init_n = len(rows)
    vals = np.vstack([vals, init_values(lab, pv)[None, :]])
    sha.append(INIT_KEY)
    rows.append((INIT_KEY, "INIT", 10 ** 9, b"", ""))
    d_init = (vals[:init_n] != vals[init_n]).sum(axis=1)
    tweak = d_init <= k
    edges: List[Tuple[int, int, int, float]] = []
    for members in buckets.values():
        if len(members) < 2:
            continue
        idx = np.array(members)
        edges += [(int(idx[i]), int(idx[j]), c, w) for i, j, c, w in edges_in(vals[idx], pv.span, k)
                  if not (tweak[idx[i]] and tweak[idx[j]])]
    for n in np.nonzero(tweak)[0]:
        w = float((np.abs(vals[n].astype(np.float32) - vals[init_n]) / pv.span).sum())
        edges.append((init_n, int(n), int(d_init[n]), w))
    # families: connected groups (union-find)
    parent = list(range(len(rows)))

    def find(x: int) -> int:
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for i, j, _, _ in edges:
        parent[find(i)] = find(j)
    groups: Dict[int, List[int]] = defaultdict(list)
    for n in range(len(rows)):
        groups[find(n)].append(n)
    adj: Dict[int, List[Tuple[int, int, float]]] = defaultdict(list)
    for i, j, c, w in edges:
        adj[i].append((j, c, w))
        adj[j].append((i, c, w))
    out = []                                                     # rows for the family table
    fam_no = 0
    for members in sorted(groups.values(), key=lambda g: (-len(g), sha[g[0]])):
        fam_no += 1
        if len(members) == 1:
            if members[0] != init_n:                             # (INIT alone: no family)
                out.append((sha[members[0]], fam_no, sha[members[0]], None, 0, 0, 0.0, "",
                            int(sha[members[0]] in factory)))
            continue
        sub = vals[members].astype(np.float32)
        dsum = (np.abs(sub[:, None, :] - sub[None, :, :]) / pv.span).sum(axis=2).sum(axis=1)
        root = min(range(len(members)), key=lambda t: (sha[members[t]] != INIT_KEY, sha[members[t]] not in factory,
                                                         -rows[members[t]][2], dsum[t], sha[members[t]]))
        root_n = members[root]
        # Prim's tree over the family's edges, from the root, on the weighted distance
        best = {root_n: (0.0, None, 0)}
        done, depth = set(), {root_n: 0}
        tree = {}
        while len(done) < len(members):
            u = min((x for x in best if x not in done), key=lambda x: (best[x][0], sha[x]))
            done.add(u)
            _, par, c = best[u]
            tree[u] = (par, c)
            if par is not None:
                depth[u] = depth[par] + 1
            for v, c2, w in adj[u]:
                if v not in done and (v not in best or w < best[v][0]):
                    best[v] = (w, u, c2)
        for u in members:
            if u == init_n:
                continue                                         # (INIT has no row: its tweaks name it)
            par, c = tree[u]
            diff = "" if par is None else describe_diff(pv, vals[par], vals[u])
            w = 0.0 if par is None else float((np.abs(vals[par].astype(np.float32) - vals[u]) / pv.span).sum())
            out.append((sha[u], fam_no, sha[root_n], None if par is None else sha[par], depth[u], c, round(w, 4), diff,
                        int(sha[u] in factory)))
    return out, len(edges), len(buckets)


def describe_diff(pv: ParamView, a: np.ndarray, b: np.ndarray) -> str:
    """'KEY a->b' for each parameter that differs (a: the parent, b: the child)."""
    return ", ".join(f"{pv.label[i]} {int(a[i])}->{int(b[i])}" for i in np.nonzero(a != b)[0])


def audio_space(takes: Path):
    """(vectors at note 60 by sound, the per-dimension scale) from takes.db, or (None, None) without it."""
    if not takes.exists():
        return None, None
    tk = sqlite3.connect(takes)
    vec = {s: np.frombuffer(v, dtype=np.float32) for s, v in tk.execute(
        "SELECT sha_sound, vec FROM take WHERE note = 60 AND NOT silent")}
    if not vec:
        return None, None
    return vec, np.stack(list(vec.values())).std(axis=0) + 1e-6


def audio_distance(vec, scale, a: str, b: str) -> Optional[float]:
    """RMS of the scaled vector difference; None when either sound has no take (silent, INIT)."""
    if vec is None or a not in vec or b not in vec:
        return None
    return float(np.sqrt(np.mean(((vec[a] - vec[b]) / scale) ** 2)))


def write(lab: sqlite3.Connection, out, takes: Path) -> None:
    vec, scale = audio_space(takes)
    rows = [r + (None if r[3] is None else audio_distance(vec, scale, r[0], r[3]),) for r in out]
    lab.execute("DROP TABLE IF EXISTS family")
    lab.execute("CREATE TABLE family (sha_sound TEXT PRIMARY KEY, family INTEGER, root TEXT, parent TEXT,"
                " depth INTEGER, n_diff INTEGER, distance REAL, diff TEXT, factory INTEGER, audio REAL)")
    lab.executemany("INSERT INTO family VALUES (?,?,?,?,?,?,?,?,?,?)", rows)
    lab.execute("CREATE INDEX IF NOT EXISTS family_no ON family(family)")
    lab.commit()


def audio_check(lab: sqlite3.Connection, takes: Path, seed: int = 9122026) -> Optional[Dict[str, float]]:
    """Median audio distance (WP3 vectors at note 60, each dimension scaled by its spread over the corpus) of
    tree edges, against random pairs of the same structure that are NOT in one family. None without takes."""
    vec, scale = audio_space(takes)
    if vec is None:
        return None

    def dist(a, b):
        return float(np.sqrt(np.mean(((vec[a] - vec[b]) / scale) ** 2)))
    fam = {s: f for s, f in lab.execute("SELECT sha_sound, family FROM family")}
    pairs = [(s, p) for s, p in lab.execute("SELECT sha_sound, parent FROM family WHERE parent IS NOT NULL")
             if s in vec and p in vec]
    e = [dist(a, b) for a, b in pairs]
    pv = ParamView(load_params())
    struct = {}
    for s, d in lab.execute("SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
                            " WHERE NOT s.is_init AND NOT s.broken"):
        struct[s] = structure(D.mask(d)[0])
    del pv
    byst: Dict[tuple, List[str]] = defaultdict(list)
    for s, st in struct.items():
        if s in vec:
            byst[st].append(s)
    rng = np.random.default_rng(seed)
    r = []
    keys = [k for k, v in byst.items() if len(v) > 1]
    for _ in range(min(20000, 10 * max(1, len(e)))):
        lst = byst[keys[int(rng.integers(len(keys)))]]
        a, b = (lst[int(i)] for i in rng.choice(len(lst), 2, replace=False))
        if fam.get(a) != fam.get(b):
            r.append(dist(a, b))
    if not e or not r:
        return None
    return {"edge_median": float(np.median(e)), "random_median": float(np.median(r)), "edges": len(e),
            "random_pairs": len(r)}


def report(lab: sqlite3.Connection, out_dir: Path, k: int, n_edges: int, n_buckets: int,
           audio: Optional[Dict[str, float]]) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    q = lab.execute
    sizes = [n for (n,) in q("SELECT COUNT(*) FROM family GROUP BY family ORDER BY 1 DESC")]
    multi = [n for n in sizes if n > 1]
    L = ["# Patch Lab WP5: families\n",
         f"Rule: same structure (OSC1 / OSC2 wave, filter type, MULTI-FX family) and at most **{k}** live parameters "
         f"different. {n_buckets} structures, {n_edges} edges.\n",
         "| | Count |", "|---|---|",
         f"| Sounds | {sum(sizes)} |", f"| Families of 2 or more | {len(multi)} |",
         f"| Sounds in them | {sum(multi)} |", f"| Sounds on their own | {sizes.count(1)} |",
         f"| Largest family | {sizes[0] if sizes else 0} |",
         f"| Family sizes 2 / 3-5 / 6-20 / over 20 | {sum(1 for n in multi if n == 2)} / "
         f"{sum(1 for n in multi if 3 <= n <= 5)} / {sum(1 for n in multi if 6 <= n <= 20)} / "
         f"{sum(1 for n in multi if n > 20)} |", ""]
    if audio:
        L.append(f"Audio check (WP3 vectors, note 60): the median distance along a family edge is "
                 f"**{audio['edge_median']:.3f}**, against **{audio['random_median']:.3f}** for random pairs of the "
                 f"same structure in different families (ratio {audio['edge_median'] / audio['random_median']:.2f}; "
                 f"{audio['edges']} edges, {audio['random_pairs']} random pairs).\n")
    L += ["## The 30 largest families\n",
          f"Each tree starts at its root; an indented line is a tweak of the line above it at one level less. FACTORY: "
          f"a sound in a file .lab/factory.txt names. *link*: audio distance to the parent (WP3); WEAK at "
          f"{WEAK_LINK} or more, as far apart as many unrelated pairs. "
          "*Changes* are from the parent.\n"]
    info = {s: (n, c, path) for s, n, c, path in q(
        "SELECT s.sha_sound, s.name, s.copies, f.path FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " JOIN file f ON f.id = p.file_id")}
    for fam, n in q("SELECT family, COUNT(*) FROM family GROUP BY family HAVING COUNT(*) > 1"
                    " ORDER BY COUNT(*) DESC, family LIMIT 30").fetchall():
        rows = q("SELECT sha_sound, parent, depth, n_diff, diff, factory, audio FROM family WHERE family = ?",
                 (fam,)).fetchall()
        kids: Dict[Optional[str], List[tuple]] = defaultdict(list)
        for r in rows:
            kids[r[1]].append(r)
        root = kids[None][0] if kids[None] else (INIT_KEY, None, 0, 0, "", 0, None)   # (INIT: no row)
        rname = "INIT (the INIT patch)" if root[0] == INIT_KEY else (info[root[0]][0] or "(no name)")
        L.append(f"### Family {fam}: {n} sounds, root *{rname}*\n")
        L.append("```")

        def walk(r, ind):
            if r[0] == INIT_KEY:
                L.append("INIT (the INIT patch)")
            else:
                name, copies, path = info[r[0]]
                fac = " FACTORY" if r[5] else ""
                link = "" if r[6] is None else f"  link {r[6]:.2f}{' WEAK' if r[6] >= WEAK_LINK else ''}"
                ch = f"  [{r[4]}]" if r[4] else ""
                L.append(f"{'  ' * ind}{name or '(no name)'}  ({copies}x, {Path(path).name}){fac}{ch}{link}")
            for c in sorted(kids.get(r[0], []), key=lambda x: x[0]):
                walk(c, ind + 1)
        walk(root, 0)
        L.append("```\n")
    (out_dir / "families.md").write_text("\n".join(L) + "\n", encoding="utf-8")
    with open(out_dir / "families.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["family", "sha_sound", "name", "copies", "root", "parent", "depth", "n_diff", "distance",
                    "changes_from_parent", "factory", "link_audio", "weak_link", "best_copy"])
        for fam, s, root, par, dep, nd, dist, diff, fac, au in q(
                "SELECT family, sha_sound, root, parent, depth, n_diff, distance, diff, factory, audio FROM family"
                " ORDER BY family, depth, sha_sound"):
            n, c, path = info[s]
            w.writerow([fam, s, n, c, root, par or "", dep, nd, dist, diff, fac,
                        "" if au is None else round(au, 3), int(au is not None and au >= WEAK_LINK), path])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--reports", type=Path, default=Path(".lab/reports"))
    ap.add_argument("--k", type=int, default=K_DEFAULT)
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    out, n_edges, n_buckets = build(lab, args.k)
    write(lab, out, args.takes)
    audio = audio_check(lab, args.takes)
    report(lab, args.reports, args.k, n_edges, n_buckets, audio)
    n_fam = len({r[1] for r in out})
    print(f"families: {len(out)} sounds in {n_fam} families ({n_edges} edges, k = {args.k}); "
          f"report in {args.reports / 'families.md'}" + (f"; audio edge/random {audio['edge_median']:.3f}/"
                                                         f"{audio['random_median']:.3f}" if audio else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
