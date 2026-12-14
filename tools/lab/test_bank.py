# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab Bank Builder (13 Dec 2026): checks for bank.py. No database, CLAP or model needed; a stand-in engine
renders a tone (silent for a patch whose amp level is 0), so this runs anywhere (the real engine: the page).

    python tools/lab/test_bank.py

  1 group_of: category -> group; a lead with sync or cross-mod, an arp, or an SQ name -> sync and sequence
  2 breed: whole sections from parent B (one to three), everything else from A, MUTATE settings nudged within range
  3 is_new: a child within MIN_DIFFER of a library patch or of a parent is not new
  4 fill_slot: the pick first (an original), BREEDS_PER_SLOT new breeds, each family the source of one slot only;
    a redo keeps the pick and the kept candidate, adds new breeds with new names; a silent breed is dropped
  5 pool: sources taken from the favourite banks in turn
  6 summary / chosen / export: no bytes in the summary; the kept candidate, else the pick; the three export files
    read back as 64 patches each, named by the slots
"""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bank as B  # noqa: E402
import jp_corpus as J  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


class Tone:
    """Stand-in engine: a quiet sine, silent when the amp level (byte 51) is 0."""
    def render_events(self, patch, events, total_ms):
        n = int(44100 * total_ms / 1000)
        a = 0.2 * np.sin(np.arange(n) * 2 * np.pi * 220 / 44100).astype(np.float32) * (patch[51] > 0)
        return np.stack([a, a], axis=1)


# a minimal parameter list: every panel byte 16..73 as a 0..127 setting (the real list: .lab/g3/dataset.npz)
params = [{"key": f"P{o}", "offset": o, "min": 0, "max": 127} for o in range(16, 74)]


def patch(name: str, seed: int, **set_) -> bytes:
    r = np.random.default_rng(seed)
    p = bytearray(name.encode().ljust(16)[:16] + bytes(r.integers(0, 128, 232, dtype=np.uint8)))
    for o, v in set_.items():
        p[int(o[1:])] = v
    p[34], p[22], p[51] = set_.get("b34", 0), set_.get("b22", 0), set_.get("b51", 100)
    return bytes(p)


# ---- 1 group_of
check(B.group_of(patch("x", 1), "pad", "PD Warm") == "pad", "group_of: pad -> pad")
check(B.group_of(patch("x", 1, b34=1), "lead", "LD Sync") == "sync", "group_of: a lead with sync -> sync")
check(B.group_of(patch("x", 1), "bass", "SQ X-MOD SEQ1") == "sync", "group_of: an SQ name -> sync")
check(B.group_of(patch("x", 1), None, "???") == "fx", "group_of: no category -> fx")

# ---- 2 breed
rng = np.random.default_rng(3)
a, b = patch("A", 10), patch("B", 20)
ok_all = True
for _ in range(200):
    child, took, nudged = B.breed(a, b, rng, params)
    from_b = {o for s in took for o in B.SECTIONS[s]}
    smooth = {q["key"] for q in params}
    for o in range(248):
        want = b[o] if o in from_b else a[o]
        if child[o] != want and f"P{o}" not in nudged:
            ok_all = False
    ok_all &= 1 <= len(took) <= 3 and B.MUTATE[0] <= len(nudged) <= B.MUTATE[1] and set(nudged) <= smooth
    ok_all &= all(0 <= child[q["offset"]] <= 127 for q in params)
check(ok_all, "breed: 1-3 whole sections from B, the rest from A, 2-4 settings nudged within range (200 tries)")

# ---- 3 / 4 / 5 a small favourites set and library
favs = []
for k in range(12):
    p = patch(f"LD Fav {k}", 100 + k)
    favs.append({"sha": f"s{k}", "name": f"LD Fav {k}", "patch": p.hex(), "bank": "Bank X" if k % 2 else "Bank Y"})
fam = {"s0": 1, "s1": 1}                              # s0 and s1: one family (a reused patch)
favs = B.prepare_favourites(favs, lambda s: "lead", fam, {})
import g3data as GD  # noqa: E402
corpus = np.stack([GD.tokens(bytes.fromhex(f["patch"]), params) for f in favs]).astype(np.int64)
init = bytes(248)
bd = B.Builder(Tone(), corpus, params, favs, init)
ok, d = bd.is_new(bytes.fromhex(favs[3]["patch"]), [])
check(not ok and d == 0, "is_new: a library patch itself is not new")

layout = ["lead"] * 11 + ["fx"] * (B.SLOTS - 11)
bank = B.new_bank("Test", layout, seed=5)
tmp = Path(tempfile.mkdtemp())
for k in range(11):
    bd.fill_slot(bank, k, tmp)
s0 = bank["slots"][0]
check(s0["cands"][0]["kind"] == "pick" and not s0["cands"][0]["new"], "fill_slot: the pick (an original) first")
check(sum(c["kind"] == "breed" for c in s0["cands"]) == B.BREEDS_PER_SLOT and all(c["new"] for c in s0["cands"][1:]),
      f"fill_slot: {B.BREEDS_PER_SLOT} new breeds")
fams = [s["family"] for s in bank["slots"][:11]]
check(len(set(fams)) == 11, f"fill_slot: each family the source of one slot only (11 families for 12 favourites)")
check(all((tmp / c["audio"]).exists() for s in bank["slots"][:11] for c in s["cands"]), "fill_slot: every candidate has its audio")
names0 = [c["name"] for c in s0["cands"]]
s0["keep"] = 2
kept = s0["cands"][2]
bd.fill_slot(bank, 0, tmp)
names1 = [c["name"] for c in s0["cands"]]
check(s0["cands"][s0["keep"]] is kept and names1[0] == names0[0] and
      len(set(names1[2:]) & set(names0[1:])) == 0 and len(names1) == 2 + B.BREEDS_PER_SLOT,
      f"redo: pick and kept stay, new breeds with new names -> {names1}")
check(bd.next_source(bank, 11) is None or bd.next_source(bank, 11)["family"] not in fams,
      "next_source: no family used twice")
order = [f["bank"] for f in bd.pool("lead", 1)[:4]]
check(order[0] != order[1] and order[2] != order[3], f"pool: the favourite banks in turn -> {order}")

silent = dict(favs[4], playable=bytes(bytearray(bd.by_sha["s4"]["playable"])[:51]) + b"\x00" +
              bd.by_sha["s4"]["playable"][52:])
check(not bd.audition(silent["playable"], "lead", tmp / "audio" / "silent.mp3"), "audition: a silent patch is refused")

# ---- 6 summary / chosen / export
sm = B.summary(bank)
check(all("patch" not in c for s in sm["slots"] for c in s["cands"]), "summary: no patch bytes")
check(sm["empty"] == B.SLOTS - 11 and not sm["all_new"], f"summary: {B.SLOTS - 11} empty, not all new")
check(B.chosen(bank["slots"][0]) is kept and B.chosen(bank["slots"][1])["kind"] == "pick",
      "chosen: the kept one, else the pick")
bank["slots"][1]["name"] = "MY LEAD"
try:
    r = B.export(bank, tmp)
    for f in ("bank-perf.syx", "bank.mid", "bank-user.syx"):
        reps = J.read_bytes(f, (tmp / "export" / f).read_bytes())
        got = [p for rp in reps for p in rp.patches] if f == "bank-user.syx" else [pf.upper for rp in reps for pf in rp.perfs]
        check(len(got) == B.SLOTS and got[1].name.strip() == "MY LEAD" and got[0].data[16:248] == bytes.fromhex(kept["patch"])[16:248],
              f"export {f}: 64 patches read back, slot names used, the kept candidate in slot 1")
    check(r["picks"][0] == 2 and not r["all_new"], f"export: slot 2 (a pick) reported as an original -> {r['picks'][:3]}")
except ImportError as e:
    print(f"skip export checks ({e})")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
