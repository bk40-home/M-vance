# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP6 acceptance: the web library reads every bank Patch Lab wrote, and the review page is complete.

    python tools/lab/test_wp6.py [--db .lab/lab.db] [--out .lab/review]

Run review.py first. Needs Node (the library's parser is JavaScript). Checks:
  1. The web library's own parser (sim/bank/bank-model.js, through bank_dump.mjs) reads every .syx under
     banks/ and unique/: each program is a SINGLE performance whose UPPER (and LOWER, a copy) carries exactly the
     sound's bytes 16..247 (jp_corpus.playable), at the slot index.csv / the page says.
  2. The clean-bank export holds every sound that is neither INIT nor broken exactly once, and nothing else.
  3. The page: one card per D2 group and per review family, each with its verdict buttons; one <audio> per review
     sound, and its MP3 exists and lasts the take's length (ffprobe, within 0.2 s).
Exit code 0 when all pass.
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import sqlite3
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import jp_corpus as J  # noqa: E402
import review as R  # noqa: E402
from engine_mvance import ROOT, MvanceEngine, load_init_patch  # noqa: E402


def library_read(files):
    """{file name: [items]} as the web library parses them."""
    r = subprocess.run(["node", str(HERE / "bank_dump.mjs")] + [str(f.resolve()) for f in files], cwd=ROOT,
                       capture_output=True, text=True, check=True)
    return {Path(d["file"]).name: d["items"] for d in map(json.loads, r.stdout.splitlines())}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--out", type=Path, default=Path(".lab/review"))
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    init = bytes(load_init_patch())
    play = {s: J.playable(d, init) for s, d in lab.execute(
        "SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id")}
    by_body = {p[J.NAME_BYTES:].hex(): s for s, p in play.items()}
    fails = []

    # 1 + 2: the unique export, through the library's parser
    rows = list(csv.DictReader(open(args.out / "unique" / "index.csv", encoding="utf-8")))
    lib = library_read(sorted((args.out / "unique").glob("*.syx")))
    bad = 0
    for r in rows:
        items = lib.get(r["bank"], [])
        it = next((i for i in items if i["kind"] == "P" and i["no"] == int(r["slot"])), None)
        if it is None or it["up"][2 * J.NAME_BYTES:] != play[r["sha_sound"]][J.NAME_BYTES:].hex() or it["lo"] != it["up"]:
            bad += 1
    if bad:
        fails.append(f"unique banks: {bad} of {len(rows)} programs not as index.csv says")
    want = {s for (s,) in lab.execute("SELECT sha_sound FROM sound WHERE NOT is_init AND NOT broken")}
    got = [r["sha_sound"] for r in rows]
    if set(got) != want or len(got) != len(set(got)):
        fails.append(f"unique banks: {len(want - set(got))} sounds missing, {len(set(got) - want)} extra, "
                     f"{len(got) - len(set(got))} twice")
    n_items = sum(len(v) for v in lib.values())
    if n_items != len(rows):
        fails.append(f"unique banks: the library reads {n_items} programs, index.csv lists {len(rows)}")

    # the review banks: every program is a known sound, and the page names its bank and slot
    page = (args.out / "review.html").read_text(encoding="utf-8")
    lib_r = library_read(sorted((args.out / "banks").glob("*.syx")))
    unknown = 0
    for name, items in lib_r.items():
        for it in items:
            s = by_body.get(it["up"][2 * J.NAME_BYTES:])
            if s is None or f"banks/{name}, slot {it['no']}" not in page:
                unknown += 1
    if unknown:
        fails.append(f"review banks: {unknown} programs that are not a known sound or not on the page")

    # 3: the page
    n_d2 = lab.execute("SELECT COUNT(*) FROM (SELECT sha_dead FROM sound WHERE NOT is_init AND NOT broken"
                       " GROUP BY sha_dead HAVING COUNT(*) > 1)").fetchone()[0]
    cards = re.findall(r'<div class="card" data-id="([^"]+)"', page)
    n_fam = len([c for c in cards if c.startswith("family-")])
    if len([c for c in cards if c.startswith("d2-")]) != n_d2 or n_fam != len(list((args.out / "banks").glob("family-*.syx"))):
        fails.append(f"page: {len(cards)} cards for {n_d2} D2 groups and the family banks")
    if page.count('class="verdict"') != len(cards):
        fails.append("page: a card without its verdict buttons")
    audios = re.findall(r'<audio id="a-([0-9a-f]+)"', page)
    plays = set(re.findall(r'class="play" data-s="([0-9a-f]+)"', page))
    if set(audios) != plays:
        fails.append(f"page: {len(plays - set(audios))} play buttons without audio")
    want_s = (MvanceEngine.NOTE_ON_MS + R.GATE_MS + R.RELEASE_MS) / 1000.0
    short = 0
    for s in audios:
        f = args.out / "audio" / f"{s}.mp3"
        if not f.exists():
            short += 1
            continue
        d = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(f)],
                           capture_output=True, text=True).stdout.strip()
        if not d or abs(float(d) - want_s) > 0.2:
            short += 1
    if short:
        fails.append(f"audio: {short} of {len(audios)} files missing or the wrong length")

    for f in fails:
        print("FAIL", f)
    print(f"test_wp6: {len(rows)} sounds in {len(lib)} unique banks; {sum(len(v) for v in lib_r.values())} programs "
          f"in {len(lib_r)} review banks; {len(cards)} cards, {len(audios)} sounds to hear; "
          f"{'all pass' if not fails else f'{len(fails)} failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
