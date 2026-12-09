# SPDX-License-Identifier: GPL-3.0-only
"""Acceptance for the tail-address fix (patch-lab/tail-address-fault-proposal-2026-12-09.md, T1' a, Kris 9 Dec).

    python tools/lab/test_tail.py .lab/corpus/Soundsets [--mid2bank build/mid2bank]

A JP-8080 patch's last 6 bytes (242..247) sent to 02 bb pp+1 00 (byte 128) belong at 242. Three readers now put
them there (the user area only): firmware/src/mv_patch.c mv_sysex_parse (so tools/mid2bank.c too),
tools/make_bank.py and sim/bank/bank-model.js. Checks:
  1. Firmware, the rule's edges (a C harness built here against mv_patch.c):
       6 bytes at 02 00 01 00          -> bytes 242..247   (the fix)
       6 bytes at 01 00 41 00          -> bytes 128..133   (the editor link's temporary area: untouched)
       5 bytes at 02 00 01 00          -> bytes 128..132   (not a tail: untouched)
  2. Firmware on the corpus: every file with a misplaced tail, through mid2bank, gives the bytes jp_corpus.py
     reads with its repair on (bytes 16..247 of every program it read).
  3. The web library (bank-model.js, through bank_dump.mjs) on the same files: the same bytes, for every user
     patch it reads.
  4. make_bank.py's bank_patches on the same files: the same bytes.
Exit code 0 when all pass. Build mid2bank first (README).
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "tools"))
import jp_corpus as J  # noqa: E402
import test_phase0 as P0  # noqa: E402

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "mv_patch.c"
static int put(uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3, uint32_t n, uint32_t at, uint32_t other)
{   /* one DT1 of n bytes 0, 1, 0, 1 .. (in range for both places, so mv_patch_sanitize keeps them) into a zeroed
     * patch; 1 if they landed at `at` and the other place stayed 0 */
    uint8_t m[64]; uint32_t i, s = 0, k = 0; mv_patch_t p; int32_t no;
    memset(&p, 0, sizeof p);
    m[k++] = 0xF0; m[k++] = 0x41; m[k++] = 0x10; m[k++] = 0x00; m[k++] = 0x06; m[k++] = 0x12;
    m[k++] = a0; m[k++] = a1; m[k++] = a2; m[k++] = a3;
    for (i = 0; i < n; i++) m[k++] = (uint8_t)(i & 1u);
    for (i = 6; i < k; i++) s += m[i];
    m[k++] = (uint8_t)((128u - (s & 127u)) & 127u); m[k++] = 0xF7;
    if (mv_sysex_parse(m, k, &p, &no) != MV_SX_OK) return 0;
    for (i = 0; i < n; i++) if (p.b[at + i] != (uint8_t)(i & 1u) || p.b[other + i] != 0u) return 0;
    return 1;
}
int main(void)
{
    int a = put(0x02, 0x00, 0x01, 0x00, 6, 242, 128), b = put(0x01, 0x00, 0x41, 0x00, 6, 128, 242),
        c = put(0x02, 0x00, 0x01, 0x00, 5, 128, 242);
    printf("%d %d %d\n", a, b, c);
    return !(a && b && c);
}
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path)
    ap.add_argument("--mid2bank", type=Path, default=ROOT / "build/mid2bank")
    args = ap.parse_args()
    fails = []

    # 1. the rule's edges, in the firmware
    with tempfile.TemporaryDirectory() as t:
        src, exe = Path(t) / "tail.c", Path(t) / "tail"
        src.write_text(HARNESS)
        subprocess.run(["cc", "-std=c99", "-I", str(ROOT / "firmware/src"), "-I", str(ROOT / "firmware/gen"),
                        str(src), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(f"  firmware edges (user tail -> 242, temp area 6 bytes -> 128, user 5 bytes -> 128): {r.stdout.strip()}")
        if r.returncode:
            fails.append("firmware: a rule edge is wrong")

    # the corpus files with a misplaced tail
    tails = []
    for path in sorted(args.root.rglob("*")):
        if path.is_file() and "__MACOSX" not in path.parts and path.suffix.lower() not in J.ARCHIVE_EXT:
            rep = J.read_bytes(str(path), path.read_bytes())[0]
            if rep.tail_moved:
                tails.append((path, rep))
    print(f"  {len(tails)} files with misplaced tails, {sum(r.tail_moved for _, r in tails)} tails")
    if not tails:
        fails.append("corpus: no file with a misplaced tail to test on")

    # 2. firmware (mid2bank) == jp_corpus repaired
    bad = n = 0
    for path, rep in tails:
        mine = P0.ours(rep)
        theirs, _ = P0.mid2bank_programs(args.mid2bank, path)
        for slot, data in theirs.items():
            if slot in mine and len(mine[slot].data) == J.PATCH_BYTES:
                n += 1
                bad += mine[slot].data[J.NAME_BYTES:] != data[J.NAME_BYTES:]
    print(f"  firmware: {n - bad} of {n} programs as jp_corpus reads them")
    if bad or not n:
        fails.append(f"firmware: {bad} programs differ")

    # 3. the web library's parser
    r = subprocess.run(["node", str(HERE / "bank_dump.mjs")] + [str(p.resolve()) for p, _ in tails], cwd=ROOT,
                       capture_output=True, text=True, check=True)
    lib = {Path(d["file"]).name: d["items"] for d in map(json.loads, r.stdout.splitlines())}
    bad = n = 0
    for path, rep in tails:
        user = {p.slot + 1: p for p in rep.patches if p.kind == "user" and len(p.data) == J.PATCH_BYTES}
        for it in lib.get(path.name, []):
            if it["kind"] == "U" and it["no"] in user:
                n += 1
                bad += it["up"][2 * J.NAME_BYTES:] != user[it["no"]].data[J.NAME_BYTES:].hex()
    print(f"  web library: {n - bad} of {n} user patches as jp_corpus reads them")
    if bad or not n:
        fails.append(f"web library: {bad} user patches differ")

    # 4. make_bank.py
    import make_bank as MB
    bad = n = 0
    for path, rep in tails:
        got = MB.bank_patches(path)
        for p in rep.patches:
            k = f"U{p.slot + 1}"
            if p.kind == "user" and k in got and len(p.data) == J.PATCH_BYTES:
                n += 1
                bad += bytes(got[k])[J.NAME_BYTES:] != p.data[J.NAME_BYTES:]
    print(f"  make_bank.py: {n - bad} of {n} user patches as jp_corpus reads them")
    if bad or not n:
        fails.append(f"make_bank.py: {bad} user patches differ")

    for f in fails:
        print("FAIL", f)
    print(f"test_tail: {'all pass' if not fails else f'{len(fails)} failed'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
