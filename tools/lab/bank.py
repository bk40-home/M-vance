#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab Bank Builder (13 Dec 2026, signed off K1c K2a K3a, G3 retrain parked): a 64-slot user bank made from
Kris's favourite banks (favourites.py), auditioned and picked by ear on bank.html, exported for the JP-8080,
JT-8000 and M-vance.

A slot holds candidates; Kris keeps one. A candidate is one of:
  pick   the favourite itself (own use only: it is the original designer's patch)
  breed  a NEW patch: the slot's favourite (parent A) crossed with another favourite of the same group (parent B)
         section by section (SECTIONS: oscillators, filter, amp, LFOs, effects - each section whole from one
         parent, so it stays coherent), plus a small mutation. Must be at least MIN_DIFFER live settings from every
         library patch and from both parents (the "new" rule), and must sound (not silent, not clipped).
  vary   a NEW patch from F2 Variations (g3gen.Creator.vary, on the server: it needs the model)

Each favourite FAMILY (WP5: a patch and its tweaked copies) is the source of at most one slot, so a reused patch
cannot take two slots. Within a group the sources are spread across the favourite banks (one from each bank in turn,
seeded shuffle within each).

State: .lab/banks/<id>/bank.json (local, git-ignored: picks are other people's patches) and audio/ (one phrase per
candidate, a random file name each). Export (export()): bank-perf.syx (64 performances: what the JP-8080, JT-8000 and M-vance read as a
bank), bank-user.syx (64 user patches, JP-8080 user bank A), bank.mid (the performance bank as a MIDI file).
Every exported patch's name is the slot's name.
"""
from __future__ import annotations

import json
import os
import secrets
import re
import sys
import time
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))

SLOTS = 64
MIN_DIFFER = 6                       # the "new" rule (as Create and Variations: g3gen.MIN_DIFFER)
BREEDS_PER_SLOT = 3                  # new candidates a fill makes per slot (plus the pick)
BREED_TRIES = 12                     # attempts per slot to find them
PARTNERS = 12                        # parent B: one of the A's this-many closest (CLAP) favourites in the group
MUTATE = (2, 4)                      # settings nudged per breed (inclusive range) ...
MUTATE_SD = 6.0                      # ... by about this much (0..127 settings only)
SILENT, CLIP = 1e-3, 0.999           # a phrase render's peak must lie between these

# ----------------------------------------------------------------------------------------------- layout and groups
GROUPS = {"lead": "Leads", "pad": "Pads and strings", "bass": "Basses", "pluck": "Plucks and arps",
          "sync": "Sync and sequence", "fx": "FX and other"}
DEFAULT_LAYOUT = ["lead"] * 16 + ["pad"] * 12 + ["bass"] * 12 + ["pluck"] * 8 + ["sync"] * 8 + ["fx"] * 8
PREFIX = {"lead": "LD", "pad": "PD", "bass": "BA", "pluck": "PL", "sync": "SQ", "fx": "FX"}
PREVIEW = {"lead": "lead", "pad": "pad", "bass": "bass", "pluck": "pluck", "sync": "arp", "fx": None}
CAT_GROUP = {"lead": "lead", "brass": "lead", "vox": "lead", "pad": "pad", "strings": "pad", "bass": "bass",
             "pluck": "pluck", "keys": "pluck", "bell": "pluck", "stab": "pluck", "arp": "sync",
             "fx": "fx", "perc": "fx"}
SEQ_NAME = re.compile(r"\b(SQ|SEQ|SEQUENCE|ARP)\b", re.I)


def group_of(patch: bytes, category: Optional[str], name: str) -> str:
    """A favourite's group. Sync and sequence: an arp, a name that says SQ / SEQ / ARP, or a lead with OSC2 sync or
    cross-mod on (the classic trance sync lead). Otherwise by category; no category: FX and other."""
    g = CAT_GROUP.get(category or "", "fx")
    if g == "sync" or SEQ_NAME.search(name or ""):
        return "sync"
    if g == "lead" and (patch[34] == 1 or patch[22] > 0):
        return "sync"
    return g


# ----------------------------------------------------------------------------------------------- breeding
# byte offsets of each section; everything else (name, bender, portamento, mono / legato, morph and velocity
# settings, the JP-8080 extras outside these) comes from parent A, so the child plays like the slot's favourite
SECTIONS = {
    "osc": [21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 73, 241, 243, 244, 246, 247],
    "filter": list(range(39, 51)),
    "amp": [51, 52, 53, 54, 55, 56, 57, 245],
    "lfo": [16, 17, 18, 19, 20],
    "fx": list(range(58, 67)),
}


def breed(a: bytes, b: bytes, rng: np.random.Generator, params: Sequence[dict]) -> Tuple[bytes, List[str], List[str]]:
    """Parent A crossed with parent B: one to three whole sections from B, the rest from A, then MUTATE settings
    nudged. Returns (child, the sections taken from B, the settings nudged)."""
    secs = list(SECTIONS)
    k = int(rng.integers(1, 4))
    take = sorted(rng.choice(secs, size=k, replace=False).tolist())
    child = bytearray(a)
    for s in take:
        for off in SECTIONS[s]:
            child[off] = b[off]
    smooth = [q for q in params if q["max"] - q["min"] >= 100 and q["offset"] < 74]   # the 0..127 panel settings
    nudged = []
    for q in rng.choice(len(smooth), size=int(rng.integers(MUTATE[0], MUTATE[1] + 1)), replace=False):
        q = smooth[int(q)]
        d = int(round(rng.normal(0, MUTATE_SD))) or int(rng.choice([-3, 3]))
        child[q["offset"]] = int(np.clip(child[q["offset"]] + d, q["min"], q["max"]))
        nudged.append(q["key"])
    return bytes(child), take, nudged


def audio_name() -> str:
    """A new candidate's audio file (relative to the bank folder): random, so moving slots never makes two
    candidates share a file."""
    return f"audio/{secrets.token_hex(5)}.mp3"


def with_name(patch: bytes, name: str) -> bytes:
    """The patch with a 16-character ASCII name."""
    return name.encode("ascii", "replace")[:16].ljust(16) + patch[16:]


# ----------------------------------------------------------------------------------------------- the builder
class Builder:
    """Fills slots. engine: the M-vance engine (renders); corpus: (tokens (N, P), params) of the library (the
    "new" rule); favs: favourites.sounds() each with "group", "family", "files" added; clap_of: sha -> CLAP
    embedding or None (choosing parent B); init: the JP INIT patch (playable bytes)."""

    def __init__(self, engine, corpus: np.ndarray, params: List[dict], favs: List[dict], init: bytes,
                 clap_of: Callable[[str], Optional[np.ndarray]] = lambda s: None) -> None:
        import jp_corpus as J
        self.e, self.corpus, self.params, self.clap_of = engine, corpus, params, clap_of
        self.favs = []
        for f in favs:
            p = J.playable(bytes.fromhex(f["patch"]), init)
            self.favs.append(dict(f, playable=p))
        self.by_sha = {f["sha"]: f for f in self.favs}

    # ---- pools
    def pool(self, group: str, seed: int) -> List[dict]:
        """The group's favourites in the order slots take them: a seeded shuffle within each favourite bank, then
        the banks taken in turn (one from each, then the next from each ...), so a bank draws on all of them. An
        empty group (no favourite of that kind) borrows from every favourite."""
        rng = np.random.default_rng(seed)
        got = [f for f in self.favs if f["group"] == group] or list(self.favs)
        per: Dict[str, List[dict]] = {}
        for i in rng.permutation(len(got)):
            per.setdefault(got[i].get("bank", ""), []).append(got[i])
        banks = list(per.values())
        rng.shuffle(banks)
        out = []
        for k in range(max(len(b) for b in banks)):
            out += [b[k] for b in banks if k < len(b)]
        return out

    def next_source(self, bank: dict, slot: int) -> Optional[dict]:
        """The next favourite of the slot's group whose family no other slot uses (None: the group is used up)."""
        used = {s["family"] for k, s in enumerate(bank["slots"]) if k != slot and s.get("family")}
        g = bank["slots"][slot]["group"]
        for f in self.pool(g, bank["seed"]):
            if f["family"] not in used and f["sha"] != bank["slots"][slot].get("source"):
                return f
        return None

    def partner(self, a: dict, group: str, rng: np.random.Generator) -> dict:
        """Parent B: another family of the group, one of A's PARTNERS closest by CLAP (crossing sounds that are
        already alike keeps the child coherent); random among the group when CLAP is unknown."""
        pool = [f for f in self.favs if f["group"] == group and f["family"] != a["family"]] or \
            [f for f in self.favs if f["family"] != a["family"]]
        ea = self.clap_of(a["sha"])
        if ea is not None:
            scored = [(float(np.dot(ea, eb)), f) for f in pool if (eb := self.clap_of(f["sha"])) is not None]
            if len(scored) >= 3:
                scored.sort(key=lambda t: -t[0])
                pool = [f for _, f in scored[:PARTNERS]]
        return pool[int(rng.integers(len(pool)))]

    # ---- the "new" rule
    def tokens(self, patch: bytes):
        import g3data as GD
        import g3gen as GG
        tok = GD.tokens(patch, self.params).astype(np.int64)
        return tok, GG.live_mask(tok, self.params, patch)

    def is_new(self, patch: bytes, others: Sequence[bytes]) -> Tuple[bool, int]:
        """At least MIN_DIFFER live settings from every library patch and from each of `others` (the parents and
        the slot's other candidates). Returns (new, live settings from the closest library patch)."""
        import g3gen as GG
        tok, live = self.tokens(patch)
        _, d = GG.nearest(tok, self.corpus, live)
        if d < MIN_DIFFER:
            return False, d
        for o in others:
            t2, _ = self.tokens(o)
            if int(((t2 != tok) & live).sum()) < MIN_DIFFER:
                return False, d
        return True, d

    # ---- audio
    def audition(self, patch: bytes, group: str, path: Path) -> bool:
        """Render the group's phrase to `path` (mp3); False when silent or clipped (nothing written)."""
        import preview as PV
        import review as R
        a = PV.render(self.e, patch, PREVIEW.get(group))
        peak = float(np.max(np.abs(a))) if len(a) else 0.0
        if not SILENT < peak < CLIP:
            return False
        path.parent.mkdir(parents=True, exist_ok=True)
        R.write_mp3(path, a)
        return True

    # ---- filling
    def fill_slot(self, bank: dict, slot: int, folder: Path, new_source: bool = False,
                  log: Callable[[str], None] = lambda m: None) -> None:
        """(Re)make a slot's candidates: the pick and BREEDS_PER_SLOT breeds. Keeps the slot's source unless
        new_source (or it has none); vary candidates and the kept one survive a redo."""
        s = bank["slots"][slot]
        if new_source or not s.get("source") or s["source"] not in self.by_sha:
            f = self.next_source(bank, slot)
            if f is None:
                log(f"slot {slot + 1}: no unused {GROUPS[s['group']]} favourite left")
                return
            s.update(source=f["sha"], family=f["family"], cands=[], keep=None)
        a = self.by_sha[s["source"]]
        rng = np.random.default_rng([bank["seed"], slot, int(time.time() * 1000) % 2 ** 31])
        kept = s["cands"][s["keep"]] if s.get("keep") is not None and s["keep"] < len(s["cands"]) else None
        cands = [c for c in s["cands"] if c["kind"] == "vary" or c is kept]
        if not any(c["kind"] == "pick" for c in cands):
            cid, au = self.new_id(s)[0], audio_name()
            if self.audition(a["playable"], s["group"], folder / au):
                cands.insert(0, {"id": cid, "kind": "pick", "name": a["name"], "patch": a["playable"].hex(),
                                 "new": False, "from": [a["name"]], "bank": a.get("bank"), "audio": au})
        made, tries = 0, 0
        while made < BREEDS_PER_SLOT and tries < BREED_TRIES:
            tries += 1
            b = self.partner(a, s["group"], rng)
            child, took, nudged = breed(a["playable"], b["playable"], rng, self.params)
            ok, near = self.is_new(child, [a["playable"], b["playable"]] +
                                   [bytes.fromhex(c["patch"]) for c in cands])
            if not ok:
                continue
            cid, tag = self.new_id(s)
            name = f"{PREFIX[s['group']]} NEW {slot + 1:02d}{tag}"
            child = with_name(child, name)
            au = audio_name()
            if not self.audition(child, s["group"], folder / au):
                continue
            cands.append({"id": cid, "kind": "breed", "name": name, "patch": child.hex(), "new": True,
                          "from": [a["name"], b["name"]], "took": took, "nudged": nudged, "nearest": near,
                          "audio": au})
            made += 1
        s["cands"] = cands
        s["keep"] = next((i for i, c in enumerate(cands) if c is kept), None)
        log(f"slot {slot + 1} ({GROUPS[s['group']]}): {a['name']} + {made} new ({tries} tries)")

    @staticmethod
    def new_id(s: dict) -> Tuple[str, str]:
        """The slot's next candidate: (id "c<n>", name tag "a".."z", then "a1".."z1" ...). Counts up for the slot's
        whole life, so a redo never repeats an earlier candidate's name."""
        n = int(s.get("next", 0))
        s["next"] = n + 1
        return f"c{n}", "abcdefghijklmnopqrstuvwxyz"[n % 26] + (str(n // 26) if n >= 26 else "")


# ----------------------------------------------------------------------------------------------- bank files
def new_bank(name: str, layout: Sequence[str] = DEFAULT_LAYOUT, seed: Optional[int] = None) -> dict:
    assert len(layout) == SLOTS and all(g in GROUPS for g in layout)
    return {"name": name, "id": bank_id(name), "created": time.strftime("%Y-%m-%d %H:%M"),
            "seed": int(seed if seed is not None else np.random.SeedSequence().entropy % (2 ** 31)),
            "slots": [{"group": g, "name": "", "lock": False, "source": None, "family": None, "cands": [],
                       "keep": None} for g in layout]}


def bank_id(name: str) -> str:
    return (re.sub(r"[^\w-]+", "-", name.strip()).strip("-").lower() or "bank")[:60]


def load(folder: Path) -> dict:
    return json.loads((folder / "bank.json").read_text(encoding="utf-8"))


def save(folder: Path, bank: dict) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    tmp = folder / "bank.json.tmp"
    tmp.write_text(json.dumps(bank, indent=1), encoding="utf-8")
    os.replace(tmp, folder / "bank.json")


def chosen(slot: dict) -> Optional[dict]:
    """The kept candidate, else the first (the pick); None for an empty slot."""
    c = slot.get("cands") or []
    if slot.get("keep") is not None and slot["keep"] < len(c):
        return c[slot["keep"]]
    return c[0] if c else None


def summary(bank: dict) -> dict:
    """The page's view: no patch bytes; per slot its chosen candidate's name and whether it is new."""
    out = {k: v for k, v in bank.items() if k != "slots"}
    out["groups"] = GROUPS
    out["slots"] = []
    for s in bank["slots"]:
        ch = chosen(s)
        out["slots"].append({k: v for k, v in s.items() if k != "cands"} | {
            "cands": [{k: v for k, v in c.items() if k != "patch"} for c in s["cands"]],
            "chosen": ch["id"] if ch else None, "new": bool(ch and ch["new"])})
    out["all_new"] = all(s["new"] for s in out["slots"])
    out["empty"] = sum(1 for s in out["slots"] if s["chosen"] is None)
    return out


def smf(messages: Sequence[bytes]) -> bytes:
    """A type-0 Standard MIDI File holding the SysEx messages (F0 .. F7), 20 ticks apart (librarians send them
    with a gap)."""
    def vlq(v: int) -> bytes:
        out = [v & 0x7F]
        while v > 0x7F:
            v >>= 7
            out.insert(0, (v & 0x7F) | 0x80)
        return bytes(out)
    trk = bytearray()
    for i, m in enumerate(messages):
        body = m[1:]                                    # after F0: length, then the rest including F7
        trk += vlq(0 if i == 0 else 20) + b"\xF0" + vlq(len(body)) + body
    trk += b"\x00\xFF\x2F\x00"
    return b"MThd" + (6).to_bytes(4, "big") + bytes([0, 0, 0, 1, 0, 96]) + \
        b"MTrk" + len(trk).to_bytes(4, "big") + bytes(trk)


def export(bank: dict, folder: Path) -> dict:
    """Write bank-perf.syx, bank-user.syx and bank.mid in folder/export. An empty slot is the JP INIT patch.
    Returns {"files": [...], "all_new": bool, "picks": [slot numbers holding an original]}."""
    import jp_patch as JP
    from engine_mvance import load_init_patch
    init = bytes(load_init_patch())
    patches, picks = [], []
    for k, s in enumerate(bank["slots"]):
        c = chosen(s)
        p = bytes.fromhex(c["patch"]) if c else init
        name = s.get("name") or (c["name"] if c else "INIT PATCH")
        patches.append(with_name(p, name))
        if c and not c["new"]:
            picks.append(k + 1)
    d = folder / "export"
    d.mkdir(parents=True, exist_ok=True)
    perf = b"".join(JP.perf_syx(p, k) for k, p in enumerate(patches))
    user = b"".join(JP.user_patch_syx(p, k) for k, p in enumerate(patches))
    (d / "bank-perf.syx").write_bytes(perf)
    (d / "bank-user.syx").write_bytes(user)
    (d / "bank.mid").write_bytes(smf(JP.split_messages(perf)))
    return {"files": ["export/bank-perf.syx", "export/bank-user.syx", "export/bank.mid"],
            "all_new": not picks, "picks": picks}


# ----------------------------------------------------------------------------------------------- favourites in
def prepare_favourites(favs: List[dict], category_of: Callable[[str], Optional[str]],
                       family_of: Dict[str, int], files_of: Dict[str, int]) -> List[dict]:
    """favourites.sounds() -> the Builder's list: each with its group, family (WP5 id; its own hash when the
    library has no family for it) and how many files it is in."""
    out = []
    for f in favs:
        p = bytes.fromhex(f["patch"])
        out.append(dict(f, group=group_of(p, category_of(f["sha"]), f["name"]),
                        family=str(family_of.get(f["sha"], f["sha"])), files=int(files_of.get(f["sha"], 1))))
    return out
