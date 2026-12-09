# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab phase 0 acceptance: jp_corpus.py reads the same patch bytes as the firmware's own parser.

    python tools/lab/test_phase0.py <sound-set folder> [--mid2bank build/mid2bank]

For every .syx / .mid file on disk (archives are not opened here), tools/mid2bank.c, which parses with the
firmware's mv_sysex_parse, writes the 64 programs it finds. Each program it read is compared with
jp_corpus.py's record for the same slot: user patch n (bank A, n < 64) or performance n's upper patch.
Compared: bytes 16..238 (the bytes both models carry, without the name: mid2bank gives a performance's
program the performance's name, not its upper patch's). Programs mid2bank reports as clamped (a value out of
range, changed by mv_patch_sanitize) are skipped, as are files that hold a user patch and a performance in the
same slot (mid2bank keeps whichever came last). Files with a wrong checksum are skipped: mid2bank drops those
messages, jp_corpus.py keeps them flagged. jp_corpus.py reads with its repair on: since the tail-address fix
(Kris 9 Dec, T1' a) the firmware too puts a JP-8080 tail sent to byte 128 of a user patch at 242, so both
readers place every message the same way. (Before that fix this test read with repair=False, as the firmware
then did.)

A difference is EXPLAINED when every differing byte belongs to a parameter whose value in the file is out of
range (the firmware's mv_patch_sanitize clamps it; jp_corpus.py keeps the file's value). Any other difference
fails the test.

Build mid2bank first (from the repo root):
    python tools/gen_params.py && python tools/gen_tables.py
    cc -std=c99 -O2 -Ifirmware/src -Ifirmware/gen tools/mid2bank.c -o build/mid2bank
Exit code 0 when every compared program matches.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "match"))
import jp_corpus as J  # noqa: E402
from engine_mvance import load_params  # noqa: E402

PROG_RE = re.compile(r"\{\s+/\*\s*(\d+) (.{0,16}?)( \(not in the file: INIT\))? \*/\s*([\d,\s]+)\}")


def mid2bank_programs(exe: Path, path: Path):
    """-> ({program index: 248 bytes} for the programs read, {program index: clamp count})"""
    r = subprocess.run([str(exe), str(path)], capture_output=True, text=True)
    upper = r.stdout.split("MV_FACTORY_LO")[0]
    progs = {}
    for m in PROG_RE.finditer(upper):
        if m.group(3):
            continue
        progs[int(m.group(1)) - 1] = bytes(int(x) for x in m.group(4).replace("\n", " ").split(",") if x.strip())
    clamped = {int(n) - 1: int(c) for n, c in re.findall(r"program (\d+): (\d+) values", r.stderr)}
    return progs, clamped


def ours(rep: J.FileReport):
    """-> {slot: patch} as mid2bank would see the file, or None when slots collide."""
    out, seen_user, seen_perf = {}, set(), set()
    for p in rep.patches:
        if p.kind == "user" and p.slot < 64:
            out[p.slot] = p                       # a later instance replaces an earlier one, as in mid2bank
            seen_user.add(p.slot)
    for pf in rep.perfs:
        if 0 <= pf.slot < 64 and pf.upper is not None:
            out[pf.slot] = pf.upper
            seen_perf.add(pf.slot)
    return None if seen_user & seen_perf else out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path)
    ap.add_argument("--mid2bank", type=Path, default=Path("build/mid2bank"))
    args = ap.parse_args()
    params = load_params()
    owner = {}                                      # patch byte -> the offset of the parameter it belongs to
    for q in params:
        for k in range(q.get("size", 1)):
            owner[q["offset"] + k] = q["offset"]
    files = progs_ok = progs_bad = explained = skipped = incomplete = 0
    for path in sorted(args.root.rglob("*")):
        if not path.is_file() or "__MACOSX" in path.parts or path.suffix.lower() in J.ARCHIVE_EXT:
            continue
        reps = J.read_bytes(str(path), path.read_bytes(), repair=True)
        rep = reps[0]
        if rep.form not in ("syx", "smf") or rep.jp_dt1 == 0:
            continue
        if rep.bad_sum:
            skipped += 1
            continue
        mine = ours(rep)
        if mine is None:
            skipped += 1
            continue
        theirs, clamped = mid2bank_programs(args.mid2bank, path)
        files += 1
        for slot, data in theirs.items():
            if clamped.get(slot) or slot not in mine:
                continue
            if mine[slot].holes:                    # part of the patch never arrived: mid2bank fills the gap from
                incomplete += 1                     # INIT, jp_corpus.py with 0; both are broken, neither compared
                continue
            a, b = mine[slot].data[:J.JP8000_BYTES], data[:J.JP8000_BYTES]
            diff = {owner.get(i, i) for i in range(J.NAME_BYTES, J.JP8000_BYTES) if a[i] != b[i]}
            if not diff:
                progs_ok += 1
            elif diff <= set(J.out_of_range(mine[slot], params)):
                explained += 1
            else:
                progs_bad += 1
                diff = [i for i in range(J.NAME_BYTES, J.JP8000_BYTES) if a[i] != b[i]][:8]
                print(f"MISMATCH {path.name} program {slot + 1}: bytes {diff}")
    print(f"test_phase0: {files} files; {progs_ok} programs identical; {explained} differ only where the file's "
          f"value is out of range (firmware clamps); {incomplete} incomplete in the file; {progs_bad} unexplained; "
          f"{skipped} files skipped")
    return 0 if progs_bad == 0 and progs_ok > 0 else 1


if __name__ == "__main__":
    sys.exit(main())
