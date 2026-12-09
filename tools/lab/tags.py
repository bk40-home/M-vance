# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G0: tags for every sound, without hand captions, from three sources.

    python tools/lab/tags.py [--db .lab/lab.db] [--takes .lab/takes.db]

  name   the patch name's own words: "LD", "Bass", "PAD", "Strings" ... give the category. Only words that say
         what the sound is count; author codes ("DST", "AZ", "LS") and placeholders ("INIT PATCH") don't.
  rules  what the WP3 render (note 60) and the patch bytes say for certain:
           envelope  plucky / slow attack / sustained (attack time, level left at key-up)
           timbre    bright / dark (brightness against the corpus: top / bottom quarter)
           motion    static / evolving (spread while held: bottom / top fifth), wobble (an LFO1 depth to pitch,
                     filter or amp at least 16 from centre in the bytes, AND heard: the analysis' LFO depth at least
                     4; the analysis alone finds "an LFO" in 98 % of takes, so it cannot decide on its own), sweep
                     (the brightness moves 6 semitones or more while held)
           effects   chorus / flanger / phaser (MULTI-FX level and type), delay (DELAY LEVEL) - from the bytes
           voice     supersaw (OSC1 wave), unison, mono, glide (bytes)
  clap   (embed.py, run where the CLAP model can be loaded) zero-shot scores per axis; written into the same
         table with source "clap".

Writes the table tag(sha_sound, axis, tag, source, score) into lab.db (rebuilt each run for sources name and
rules; the clap rows are kept). score: 1.0 for name and rules; CLAP's own score for clap.
The vocabulary (VOCAB) is the one Kris corrects against (label.py) and the one CLAP is asked about.
"""
from __future__ import annotations

import argparse
import json
import re
import sqlite3
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

# The vocabulary: axis -> tags. category is one per sound; the other axes may hold several (or none).
VOCAB: Dict[str, Tuple[str, ...]] = {
    "category": ("bass", "lead", "pad", "pluck", "stab", "strings", "brass", "keys", "bell", "arp", "fx", "perc",
                 "vox"),
    "timbre": ("bright", "dark", "warm", "harsh", "hollow", "thin", "fat"),
    "motion": ("static", "evolving", "wobble", "sweep"),
    "envelope": ("plucky", "slow attack", "sustained"),
    "effects": ("chorus", "flanger", "phaser", "delay"),
    "voice": ("supersaw", "unison", "mono", "glide"),
}
SINGLE_AXES = ("category",)

# name words -> category. Whole words, case ignored. Order matters only for documentation; the first match in
# the name (left to right) wins.
NAME_WORDS: Dict[str, str] = {
    **dict.fromkeys(("BASS", "BS", "BAS", "SUB", "SUBBASS", "SYNBASS", "SYNTHBASS", "ACIDBASS", "BASSLINE"), "bass"),
    **dict.fromkeys(("LEAD", "LD", "SOLO", "LEADS"), "lead"),
    **dict.fromkeys(("PAD", "PD", "PADS"), "pad"),
    **dict.fromkeys(("PLUCK", "PLK", "PLUCKS"), "pluck"),
    **dict.fromkeys(("STAB", "STABS", "HIT", "CHORD", "CHORDS"), "stab"),
    **dict.fromkeys(("STRINGS", "STRING", "STR", "STRS", "STRNGS"), "strings"),
    **dict.fromkeys(("BRASS", "BR", "HORN", "HORNS", "TRUMPET"), "brass"),
    **dict.fromkeys(("PIANO", "EP", "ORGAN", "CLAV", "KEYS", "KEY", "RHODES", "HARPSI", "CLAVINET"), "keys"),
    **dict.fromkeys(("BELL", "BELLS", "MALLET", "MARIMBA", "VIBES", "CHIME", "CHIMES"), "bell"),
    **dict.fromkeys(("ARP", "ARPS", "SEQ", "SEQUENCE", "ARPEGGIO"), "arp"),
    **dict.fromkeys(("FX", "SFX", "NOISE", "ZAP", "LASER", "WIND", "SIREN"), "fx"),
    **dict.fromkeys(("KICK", "SNARE", "HAT", "HIHAT", "PERC", "DRUM", "DRUMS", "TOM", "CLAP", "CYMBAL", "PERCS"),
                    "perc"),
    **dict.fromkeys(("VOICE", "VOX", "CHOIR", "VOCAL", "AAH", "OOH"), "vox"),
}
NAME_TIMBRE = {"BRIGHT": "bright", "DARK": "dark", "WARM": "warm", "HARSH": "harsh", "HOLLOW": "hollow",
               "THIN": "thin", "FAT": "fat"}
PLACEHOLDERS = ("INIT PATCH", "JP AU/VST PLUGIN")

# rule thresholds (WP3 measures at note 60)
SLOW_ATTACK_S = 0.15        # s: attack at or above -> slow attack
PLUCK_HELD_DB = -20.0       # dB re peak at key-up: at or below, with a fast attack -> plucky
PLUCK_ATTACK_S = 0.03       # s: "fast attack" for plucky
SUSTAIN_HELD_DB = -6.0      # dB re peak at key-up: above -> sustained
BRIGHT_Q, DARK_Q = 0.75, 0.25            # corpus quantiles of brightness_st
EVOLVING_Q, STATIC_Q = 0.80, 0.20        # corpus quantiles of movement_db
WOBBLE_BYTE = 16            # LFO1 depth (bytes 25 / 44 / 52) this far from 64 at least -> an LFO is routed
WOBBLE_HEARD = 4.0          # analyse.wobble depth at least (its median, 9 Dec 2026) -> and it is heard
SWEEP_ST = 6.0              # semitones: centroid change over the held part -> sweep
N_TRACK = 40                # points in the WP3 centroid track (describe.N_TRACK)


def name_tags(name: str) -> List[Tuple[str, str]]:
    """(axis, tag) pairs the name says. The first category word wins; timbre words all count."""
    if not name or name.strip().upper() in PLACEHOLDERS:
        return []
    words = [w.upper() for w in re.findall(r"[A-Za-z]+", name.replace("E.P.", "EP"))]
    out: List[Tuple[str, str]] = []
    cat = next((NAME_WORDS[w] for w in words if w in NAME_WORDS), None)
    if cat:
        out.append(("category", cat))
    out += [("timbre", NAME_TIMBRE[w]) for w in words if w in NAME_TIMBRE]
    return out


def byte_tags(b: bytes) -> List[Tuple[str, str]]:
    """(axis, tag) pairs the patch bytes say for certain."""
    out: List[Tuple[str, str]] = []
    if b[62] > 0:                                           # MULTI-FX LEVEL, TYPE (byte 61)
        out.append(("effects", "chorus" if b[61] <= 3 else "flanger" if b[61] <= 6 else "phaser"))
    if b[66] > 0:                                           # DELAY LEVEL
        out.append(("effects", "delay"))
    if b[30] == 0:                                          # OSC1 WAVE: SUPER SAW
        out.append(("voice", "supersaw"))
    if len(b) > 243 and b[243]:                             # UNISON (JP-8080)
        out.append(("voice", "unison"))
    if b[71]:                                               # MONO
        out.append(("voice", "mono"))
    if b[69]:                                               # PORTAMENTO
        out.append(("voice", "glide"))
    return out


def sound_tags(d: dict, centroid: Optional[np.ndarray], q: Dict[str, float], b: bytes) -> List[Tuple[str, str]]:
    """(axis, tag) pairs the WP3 description of the note-60 take says (with the bytes, for wobble).
    q: the corpus quantiles."""
    out: List[Tuple[str, str]] = []
    att = d["amp_env"].get("attack_s") or 0.0
    if att >= SLOW_ATTACK_S:
        out.append(("envelope", "slow attack"))
    elif att < PLUCK_ATTACK_S and d["held_db"] <= PLUCK_HELD_DB:
        out.append(("envelope", "plucky"))
    if d["held_db"] > SUSTAIN_HELD_DB:
        out.append(("envelope", "sustained"))
    br = d.get("brightness_st")
    if br is not None:
        if br >= q["bright"]:
            out.append(("timbre", "bright"))
        elif br <= q["dark"]:
            out.append(("timbre", "dark"))
    mv = d.get("movement_db", 0.0)
    lfo = d.get("lfo")
    routed = max(abs(b[25] - 64), abs(b[44] - 64), abs(b[52] - 64)) >= WOBBLE_BYTE
    wob = routed and bool(lfo) and (lfo.get("depth") or 0.0) >= WOBBLE_HEARD
    if wob:
        out.append(("motion", "wobble"))
    if mv >= q["evolving"]:
        out.append(("motion", "evolving"))
    elif mv <= q["static"] and not wob:
        out.append(("motion", "static"))
    if centroid is not None:
        held = centroid[: int(N_TRACK * 2300 / 4300)]          # the held part of the track (key-up at 2.3 of 4.3 s)
        held = held[held > -40]                               # (frames with sound; features.py floors at -80)
        if len(held) > 3 and abs(float(np.median(held[-3:]) - np.median(held[:3]))) >= SWEEP_ST:
            out.append(("motion", "sweep"))
    return out


def centroid_of(vec: bytes) -> np.ndarray:
    """The D4 centroid track from a WP3 vector (describe.VEC_LAYOUT: after 3 x 64 mel and the loudness track)."""
    v = np.frombuffer(vec, dtype=np.float32)
    a = 3 * 64 + N_TRACK
    return v[a:a + N_TRACK]


def build(lab: sqlite3.Connection, takes: Path) -> Dict[str, int]:
    lab.execute("CREATE TABLE IF NOT EXISTS tag (sha_sound TEXT, axis TEXT, tag TEXT, source TEXT, score REAL)")
    lab.execute("DELETE FROM tag WHERE source IN ('name', 'rules')")
    rows = lab.execute("SELECT s.sha_sound, s.name, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
                       " WHERE NOT s.is_init AND NOT s.broken").fetchall()
    desc, cent = {}, {}
    if takes.exists():
        tk = sqlite3.connect(takes)
        for s, d, v in tk.execute("SELECT sha_sound, desc, vec FROM take WHERE note = 60 AND NOT silent"):
            desc[s] = json.loads(d)
            cent[s] = centroid_of(v)
    br = [d["brightness_st"] for d in desc.values() if d.get("brightness_st") is not None]
    mv = [d["movement_db"] for d in desc.values()]
    q = {"bright": float(np.quantile(br, BRIGHT_Q)), "dark": float(np.quantile(br, DARK_Q)),
         "evolving": float(np.quantile(mv, EVOLVING_Q)), "static": float(np.quantile(mv, STATIC_Q))} if br else {}
    out = []
    for s, name, data in rows:
        for ax, t in name_tags(name):
            out.append((s, ax, t, "name", 1.0))
        tags = byte_tags(data) + (sound_tags(desc[s], cent.get(s), q, data) if s in desc else [])
        out += [(s, ax, t, "rules", 1.0) for ax, t in dict.fromkeys(tags)]
    lab.executemany("INSERT INTO tag VALUES (?,?,?,?,?)", out)
    lab.execute("CREATE INDEX IF NOT EXISTS tag_sound ON tag(sha_sound)")
    lab.execute("DROP TABLE IF EXISTS tag_meta")
    lab.execute("CREATE TABLE tag_meta (key TEXT PRIMARY KEY, value TEXT)")
    lab.executemany("INSERT INTO tag_meta VALUES (?,?)", [("vocab", json.dumps(VOCAB)), ("quantiles", json.dumps(q))])
    lab.commit()
    n_named = lab.execute("SELECT COUNT(DISTINCT sha_sound) FROM tag WHERE source = 'name' AND axis = 'category'"
                          ).fetchone()[0]
    return {"sounds": len(rows), "with_name_category": n_named, "rows": len(out)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    n = build(lab, args.takes)
    by = dict(lab.execute("SELECT axis || ':' || tag, COUNT(*) FROM tag WHERE source = 'rules' GROUP BY 1"))
    cats = dict(lab.execute("SELECT tag, COUNT(*) FROM tag WHERE source = 'name' AND axis = 'category' GROUP BY tag"))
    print(f"tags: {n['sounds']} sounds; {n['with_name_category']} have a category from their name; {n['rows']} tags")
    print("  name categories: " + ", ".join(f"{k} {v}" for k, v in sorted(cats.items(), key=lambda kv: -kv[1])))
    print("  rule tags: " + ", ".join(f"{k} {v}" for k, v in sorted(by.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
