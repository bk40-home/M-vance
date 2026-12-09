# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP1 acceptance: the database holds what the folder holds, and its patch bytes survive a round trip.

    python tools/lab/test_wp1.py .lab/corpus/Soundsets [--db .lab/lab.db]

Run tools/lab/store.py first. Checks:
  1. Counts: patch occurrences and performances in the database = those jp_corpus.py reads from the folder.
  2. Hashes: every stored sha_all / sha_sound is the hash of the stored bytes.
  3. Round trip: each sound's best copy, written as a user-patch .syx by tools/match/jp_patch.py and read
     back by jp_corpus.py, gives the same bytes (JP-8000 copies: the 239 they have; the rest of the 248 are
     the engine INIT's: jp_corpus.playable).
  4. Representative: no sound's best copy has a worse jp_corpus.preference than another of its copies.
Exit code 0 when all pass.
"""
from __future__ import annotations

import argparse
import sqlite3
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import jp_corpus as J  # noqa: E402
import jp_patch  # noqa: E402
from engine_mvance import load_init_patch  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    args = ap.parse_args()
    con = sqlite3.connect(args.db)
    fails = []
    reps = J.read_tree(args.root)
    n_pat = len(J.all_patches(reps))
    n_perf = sum(len(r.perfs) for r in reps)
    db_pat = con.execute("SELECT COUNT(*) FROM patch").fetchone()[0]
    db_perf = con.execute("SELECT COUNT(*) FROM perf").fetchone()[0]
    if (n_pat, n_perf) != (db_pat, db_perf):
        fails.append(f"counts: folder {n_pat} patches / {n_perf} perfs, database {db_pat} / {db_perf}")

    bad_hash = 0
    for data, sa, ss in con.execute("SELECT data, sha_all, sha_sound FROM patch"):
        p = J.Patch("", "", 0, data)
        bad_hash += (p.sha_all() != sa) + (p.sha_sound() != ss)
    if bad_hash:
        fails.append(f"hashes: {bad_hash} stored hashes do not match their bytes")

    init = bytes(load_init_patch())
    trips = bad_trip = 0
    for (data,) in con.execute("SELECT p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id WHERE NOT s.broken"):
        back = J.read_bytes("trip.syx", jp_patch.user_patch_syx(J.playable(data, init), 0))[0].patches[0].data
        trips += 1
        if back[:len(data)] != data:
            bad_trip += 1
    if bad_trip:
        fails.append(f"round trip: {bad_trip} of {trips} sounds came back different")

    by_sound = {}
    for p in J.all_patches(reps):
        by_sound.setdefault(p.sha_sound(), []).append(J.preference(p))
    worse = 0
    for sha, data, flags, kind, slot, path in con.execute(
            "SELECT s.sha_sound, p.data, p.flags, p.kind, p.slot, f.path FROM sound s JOIN patch p ON p.id ="
            " s.rep_patch_id JOIN file f ON f.id = p.file_id"):
        mine = J.preference(J.Patch(path, kind, slot, data, flags=flags))
        if mine > min(by_sound[sha]):
            worse += 1
    if worse:
        fails.append(f"representative: {worse} sounds do not use their best copy")

    for f in fails:
        print("FAIL", f)
    print(f"test_wp1: {db_pat} patches, {db_perf} performances, {trips} round trips; "
          f"{'all pass' if not fails else f'{len(fails)} checks failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
