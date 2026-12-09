# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab: reduce a WORKING COPY of a sound-set folder to the files that hold something no other file has.

    python tools/lab/prune.py .lab/corpus/Soundsets              (dry run: prints and logs what it would do)
    python tools/lab/prune.py .lab/corpus/Soundsets --apply      (does it)

Only for a working copy: Kris keeps the original (Kris, 9 Dec 2026: "delete and only keep relevant files in the
source folder as we go. I have the original"). Every action is written to <folder>/../prune-log.csv.

Steps, in order:
  1. Archives (.zip / .rar): each member that holds patch data is written next to the archive, in a folder
     named after it; then the archive is removed. An archive that cannot be opened is removed (logged).
  2. Files that hold no JP patch data are removed: text, PDF, installers, audio, macOS litter, an all-zero
     file, a file whose every patch is an INIT sound (jp_corpus.is_init: by sound, not by name).
  3. Redundant files are removed. Files are ranked best first (phase 0 delivery, P1):
        good checksums, then no misplaced tails, then JP-8080 length, then folder
        (vendor folder, then _Freeware / _unreleased, then _unsorted/Trance, then _unsorted), then path.
     Walking that order, a file is kept if it adds at least one sound (D1 hash, INIT sounds left out) or one
     performance (upper sound, lower sound, key mode) that no kept file has. Otherwise it is removed.
"""
from __future__ import annotations

import argparse
import csv
import shutil
import sys
from pathlib import Path
from typing import List, Set, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jp_corpus as J  # noqa: E402

def contributions(rep: J.FileReport, ref) -> Tuple[Set[str], Set[tuple]]:
    """(sounds, performances) a file holds. INIT sounds (jp_corpus.is_init) are not counted."""
    sounds = {p.sha_sound() for p in rep.patches if not J.is_init(p, ref)}
    perfs: Set[tuple] = set()
    for pf in rep.perfs:
        live = [p for p in (pf.upper, pf.lower) if p is not None and not J.is_init(p, ref)]
        sounds |= {p.sha_sound() for p in live}
        if live:
            km = pf.common[0x10] if rep.form != "winjplib-pfm" and len(pf.common) > 0x10 else -1
            perfs.add((pf.upper.sha_sound() if pf.upper else "", pf.lower.sha_sound() if pf.lower else "", km))
    return sounds, perfs


def rank(rep: J.FileReport, rel: Path) -> tuple:
    pats = [p for p in rep.patches] + [p for pf in rep.perfs for p in (pf.upper, pf.lower) if p is not None]
    jp8000 = sum(1 for p in pats if p.model == "JP-8000") / max(1, len(pats))
    return (rep.bad_sum > 0, rep.tail_moved > 0, jp8000, J.folder_rank(rel), str(rel).lower())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path, help="a working copy of the sound-set folder")
    ap.add_argument("--apply", action="store_true", help="do it (default: dry run)")
    args = ap.parse_args()
    root: Path = args.root.resolve()
    log: List[List[str]] = []

    def remove(path: Path, why: str) -> None:
        log.append(["remove", str(path.relative_to(root)), why])
        if args.apply:
            shutil.rmtree(path) if path.is_dir() else path.unlink()

    # 1. archives -> files
    for arc in sorted(p for p in root.rglob("*") if p.is_file() and p.suffix.lower() in J.ARCHIVE_EXT):
        reps = J.read_bytes(str(arc), arc.read_bytes())
        useful = [r for r in reps if r.patches or r.perfs]
        if not useful:
            remove(arc, "archive: " + ("; ".join(r.note for r in reps if r.note) or "no patch data"))
            continue
        dest = arc.parent / arc.stem
        for r in useful:
            member = r.source.split("!", 1)[1]
            out = dest / Path(member).name
            log.append(["extract", str(out.relative_to(root)), f"from {arc.name}"])
            if args.apply:
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(_member_bytes(arc, member))
        remove(arc, f"archive: {len(useful)} members extracted")

    # 2 + 3. read what is left (after extraction when applied)
    files = []
    ref = J.init_reference(J.all_patches(J.read_tree(root)))
    for p in sorted(x for x in root.rglob("*") if x.is_file()):
        rel = p.relative_to(root)
        if "__MACOSX" in rel.parts or p.name.startswith("._") or p.name == ".DS_Store":
            remove(p, "macOS litter")
            continue
        if p.suffix.lower() in J.ARCHIVE_EXT:
            continue                                    # dry run: still there, handled in step 1
        rep = J.read_bytes(str(rel), p.read_bytes())[0]
        sounds, perfs = contributions(rep, ref)
        if not sounds and not perfs:
            remove(p, rep.note or ("only INIT sounds" if rep.patches or rep.perfs else f"no patch data ({rep.form})"))
            continue
        files.append((rank(rep, rel), p, sounds, perfs))
    kept_s: Set[str] = set()
    kept_p: Set[tuple] = set()
    for _, p, sounds, perfs in sorted(files, key=lambda f: f[0]):
        new_s, new_p = sounds - kept_s, perfs - kept_p
        if new_s or new_p:
            kept_s |= sounds
            kept_p |= perfs
            log.append(["keep", str(p.relative_to(root)), f"{len(new_s)} new sounds, {len(new_p)} new performances"])
        else:
            remove(p, f"redundant: its {len(sounds)} sounds and {len(perfs)} performances are in kept files")
    if args.apply:                                      # empty folders left behind
        for d in sorted((d for d in root.rglob("*") if d.is_dir()), key=lambda d: -len(d.parts)):
            if not any(d.iterdir()):
                d.rmdir()
    logf = root.parent / "prune-log.csv"
    with open(logf, "w", newline="", encoding="utf-8") as f:
        csv.writer(f).writerows([["action", "path", "why"]] + log)
    n = {a: sum(1 for r in log if r[0] == a) for a in ("extract", "remove", "keep")}
    print(f"prune ({'applied' if args.apply else 'dry run'}): {n['keep']} files kept, {n['remove']} removed, "
          f"{n['extract']} extracted; {len(kept_s)} sounds, {len(kept_p)} performances; log {logf}")
    return 0


def _member_bytes(arc: Path, member: str) -> bytes:
    """One archive member's bytes (zip, or rar through the rarfile package)."""
    import io
    import zipfile
    data = arc.read_bytes()
    if arc.suffix.lower() == ".zip":
        return zipfile.ZipFile(io.BytesIO(data)).read(member)
    import rarfile
    return rarfile.RarFile(io.BytesIO(data)).read(member)


if __name__ == "__main__":
    sys.exit(main())
