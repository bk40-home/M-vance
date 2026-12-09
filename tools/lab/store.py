# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP1 + WP2: build the corpus database and the duplicate report.

    python tools/lab/store.py .lab/corpus/Soundsets [--db .lab/lab.db] [--reports .lab/reports]

Rebuilds the SQLite file from scratch on every run, so the folder is always the master copy. Writes:

  .lab/lab.db
    file    one row per file: path (relative to the folder), form, folder rank, problems
    patch   one row per patch occurrence (single patches and performance layers): provenance, name, model,
            flags, the bytes as found (data), and the four identity hashes:
              sha_all    D0  every byte, the name included
              sha_sound  D1  bytes 16..238 (name ignored; the bytes JP-8000 and JP-8080 share)
              sha_panel  D1p bytes 16..73 (morph / velocity ignored)
              sha_dead   D2  dead.py: dead bytes masked, plus UNISON / DETUNE / GAIN (same sound when played)
            is_init (jp_corpus.is_init), broken (incomplete, or a value out of range: no D2 hash)
    perf    one row per performance: name, KEY MODE, its two patches, and perf_key (upper D1, lower D1, mode)
    sound   one row per D1 sound: the copy that stands for it (jp_corpus.preference), how many copies,
            in how many files, its D2 hash
    meta    when, from where, and the counts
  .lab/reports/duplicates.md   the tiers, and every D2 group that joins different D1 sounds
  .lab/reports/duplicates.csv  every D1 sound with its D2 group and its copies (for sorting by hand)

Read-only on the sound-set folder.
"""
from __future__ import annotations

import argparse
import csv
import datetime as dt
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path
from typing import Dict, List

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import jp_corpus as J  # noqa: E402
from engine_mvance import load_params  # noqa: E402

SCHEMA = """
CREATE TABLE meta  (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE file  (id INTEGER PRIMARY KEY, path TEXT UNIQUE, form TEXT, bytes INTEGER, folder_rank INTEGER,
                    messages INTEGER, bad_sum INTEGER, tail_moved INTEGER, other INTEGER, unused_addr INTEGER,
                    note TEXT);
CREATE TABLE perf  (id INTEGER PRIMARY KEY, file_id INTEGER REFERENCES file(id), slot INTEGER, name TEXT,
                    key_mode INTEGER, common BLOB, upper_id INTEGER, lower_id INTEGER, flags TEXT, perf_key TEXT);
CREATE TABLE patch (id INTEGER PRIMARY KEY, file_id INTEGER REFERENCES file(id), kind TEXT, slot INTEGER,
                    perf_id INTEGER REFERENCES perf(id), name TEXT, model TEXT, nbytes INTEGER, holes INTEGER,
                    flags TEXT, out_of_range TEXT, is_init INTEGER, broken INTEGER, data BLOB,
                    sha_all TEXT, sha_sound TEXT, sha_panel TEXT, sha_dead TEXT, dead_rules TEXT);
CREATE TABLE sound (sha_sound TEXT PRIMARY KEY, rep_patch_id INTEGER REFERENCES patch(id), name TEXT,
                    copies INTEGER, files INTEGER, is_init INTEGER, broken INTEGER, sha_panel TEXT, sha_dead TEXT);
CREATE INDEX patch_sound ON patch(sha_sound);
CREATE INDEX patch_dead ON patch(sha_dead);
CREATE INDEX sound_dead ON sound(sha_dead);
"""


def build(root: Path, db: Path) -> sqlite3.Connection:
    params = load_params()
    reps = J.read_tree(root)
    ref = J.init_reference(J.all_patches(reps))
    if db.exists():
        db.unlink()
    db.parent.mkdir(parents=True, exist_ok=True)
    con = sqlite3.connect(db)
    con.executescript(SCHEMA)

    def add_patch(fid: int, p: J.Patch, perf_id=None) -> int:
        oor = J.out_of_range(p, params)
        broken = bool(oor) or p.holes > 0 or p.model == "partial"
        dead_hash, rules = ("", []) if broken else (D.sha_dead(p.data), D.dead_bytes(p.data)[1])
        cur = con.execute(
            "INSERT INTO patch (file_id, kind, slot, perf_id, name, model, nbytes, holes, flags, out_of_range,"
            " is_init, broken, data, sha_all, sha_sound, sha_panel, sha_dead, dead_rules)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (fid, p.kind, p.slot, perf_id, p.name, p.model, len(p.data), p.holes, p.flags,
             " ".join(map(str, oor)), int(J.is_init(p, ref)), int(broken), p.data, p.sha_all(), p.sha_sound(),
             p.sha_panel(), dead_hash, " ".join(rules)))
        return int(cur.lastrowid)

    occ: List[tuple] = []                       # (patch, patch id, file path) for the sound table
    for r in reps:
        if r.form in ("skipped", "unknown", "archive") and not (r.patches or r.perfs):
            continue
        rel = Path(r.source.split("!")[0])
        fid = int(con.execute(
            "INSERT INTO file (path, form, bytes, folder_rank, messages, bad_sum, tail_moved, other, unused_addr,"
            " note) VALUES (?,?,?,?,?,?,?,?,?,?)",
            (r.source, r.form, r.size, J.folder_rank(rel), r.messages, r.bad_sum, r.tail_moved, r.other,
             r.unused_addr, r.note)).lastrowid)
        for p in r.patches:
            occ.append((p, add_patch(fid, p), r.source))
        for pf in r.perfs:
            km = pf.common[0x10] if r.form != "winjplib-pfm" and len(pf.common) > 0x10 else None
            key = "|".join([pf.upper.sha_sound() if pf.upper else "", pf.lower.sha_sound() if pf.lower else "",
                            "" if km is None else str(km)])
            pid = int(con.execute(
                "INSERT INTO perf (file_id, slot, name, key_mode, common, flags, perf_key) VALUES (?,?,?,?,?,?,?)",
                (fid, pf.slot, pf.name, km, pf.common, pf.flags, key)).lastrowid)
            ids = []
            for p in (pf.upper, pf.lower):
                if p is None:
                    ids.append(None)
                    continue
                ids.append(add_patch(fid, p, pid))
                occ.append((p, ids[-1], r.source))
            con.execute("UPDATE perf SET upper_id = ?, lower_id = ? WHERE id = ?", (ids[0], ids[1], pid))

    by_sound: Dict[str, List[tuple]] = defaultdict(list)
    for p, pid, src in occ:
        by_sound[p.sha_sound()].append((p, pid, src))
    for sha, lst in by_sound.items():
        lst.sort(key=lambda t: J.preference(t[0]))
        p, pid, _ = lst[0]
        row = con.execute("SELECT is_init, broken, sha_dead FROM patch WHERE id = ?", (pid,)).fetchone()
        con.execute("INSERT INTO sound VALUES (?,?,?,?,?,?,?,?,?)",
                    (sha, pid, p.name, len(lst), len({t[2] for t in lst}), row[0], row[1], p.sha_panel(), row[2]))
    meta = {"built": dt.datetime.now().isoformat(timespec="seconds"), "root": str(root),
            "files": str(len(reps)), "occurrences": str(len(occ)), "sounds_d1": str(len(by_sound))}
    con.executemany("INSERT INTO meta VALUES (?,?)", meta.items())
    con.commit()
    return con


def report(con: sqlite3.Connection, out: Path) -> str:
    out.mkdir(parents=True, exist_ok=True)
    q = con.execute
    n_occ = q("SELECT COUNT(*) FROM patch").fetchone()[0]
    n_init = q("SELECT COUNT(*) FROM patch WHERE is_init").fetchone()[0]
    n_broken = q("SELECT COUNT(*) FROM sound WHERE broken AND NOT is_init").fetchone()[0]
    live = "FROM patch WHERE NOT is_init"
    d0 = q(f"SELECT COUNT(DISTINCT sha_all) {live}").fetchone()[0]
    d1 = q(f"SELECT COUNT(DISTINCT sha_sound) {live}").fetchone()[0]
    d1p = q(f"SELECT COUNT(DISTINCT sha_panel) {live}").fetchone()[0]
    d2 = q("SELECT COUNT(DISTINCT sha_dead) FROM sound WHERE NOT is_init AND NOT broken").fetchone()[0] + n_broken
    perfs = q("SELECT COUNT(*), COUNT(DISTINCT perf_key) FROM perf").fetchone()
    built = q("SELECT value FROM meta WHERE key = 'built'").fetchone()[0]
    L: List[str] = ["# Patch Lab: duplicates (WP1 + WP2)\n",
                    f"Built {built} by `tools/lab/store.py`.\n",
                    "## Tiers\n", "| | Count |", "|---|---|",
                    f"| Patch occurrences (single patches + performance layers) | {n_occ} |",
                    f"| — INIT sounds (left out below) | {n_init} |",
                    f"| D0 unique: same bytes and name | {d0} |",
                    f"| D1 unique: same sound bytes, name ignored | {d1} |",
                    f"| D1p unique: same panel bytes (morph / velocity ignored) | {d1p} |",
                    f"| **D2 unique: same sound when played (dead bytes masked)** | **{d2}** |",
                    f"| — of those, broken copies (out of range or incomplete: not masked) | {n_broken} |",
                    f"| Performances / unique (upper, lower, key mode) | {perfs[0]} / {perfs[1]} |", ""]
    multi = q("SELECT COUNT(*), SUM(copies - 1) FROM sound WHERE NOT is_init AND copies > 1").fetchone()
    L += ["## D1: the same sound in more than one place\n",
          f"{multi[0]} sounds have more than one copy ({multi[1]} extra copies in all; performance layers count). "
          "The most copied:\n", "| Sound | Copies | Files | Best copy |", "|---|---|---|---|"]
    for name, copies, files, path in q(
            "SELECT s.name, s.copies, s.files, f.path FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
            " JOIN file f ON f.id = p.file_id WHERE NOT s.is_init ORDER BY s.copies DESC LIMIT 20"):
        L.append(f"| {name or '(no name)'} | {copies} | {files} | `{path}` |")
    L.append("")
    groups = q("SELECT sha_dead, COUNT(*) n FROM sound WHERE NOT is_init AND NOT broken GROUP BY sha_dead"
               " HAVING n > 1 ORDER BY n DESC").fetchall()
    L += ["## D2 groups: different bytes, same sound\n",
          f"{len(groups)} groups. The first sound in each group is the one that stands for it. *Differs in* lists "
          "the parameter bytes where the others differ from it; all of them are dead in that patch.\n",
          "| Group | Sound | Copies | File (best copy) | Differs in |", "|---|---|---|---|---|"]
    rows_csv = []
    for gi, (h, _) in enumerate(groups, 1):
        members = q("SELECT s.sha_sound, s.name, s.copies, f.path, p.data FROM sound s JOIN patch p ON p.id ="
                    " s.rep_patch_id JOIN file f ON f.id = p.file_id WHERE s.sha_dead = ? ORDER BY s.copies DESC",
                    (h,)).fetchall()
        first = members[0][4]
        for k, (sha, name, copies, path, data) in enumerate(members):
            diff = [i for i in range(J.NAME_BYTES, min(len(first), len(data))) if first[i] != data[i]]
            L.append(f"| {gi} | {name or '(no name)'} | {copies} | `{path}` | {'' if k == 0 else diff[:10]} |")
    for sha, name, copies, files, init, broken, h, path in q(
            "SELECT s.sha_sound, s.name, s.copies, s.files, s.is_init, s.broken, s.sha_dead, f.path FROM sound s"
            " JOIN patch p ON p.id = s.rep_patch_id JOIN file f ON f.id = p.file_id ORDER BY s.sha_dead, s.copies DESC"):
        rows_csv.append([sha, h, name, copies, files, init, broken, path])
    with open(out / "duplicates.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["sha_sound", "sha_dead", "name", "copies", "files", "is_init", "broken", "best_copy"])
        w.writerows(rows_csv)
    md = "\n".join(L) + "\n"
    (out / "duplicates.md").write_text(md, encoding="utf-8")
    return md


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--reports", type=Path, default=Path(".lab/reports"))
    args = ap.parse_args()
    con = build(args.root, args.db)
    report(con, args.reports)
    s = con.execute("SELECT COUNT(*) FROM sound WHERE NOT is_init").fetchone()[0]
    print(f"store: {args.db} built; {s} sounds (D1, INIT left out); reports in {args.reports}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
