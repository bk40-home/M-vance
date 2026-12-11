# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP3: render every unique sound on the M-vance engine and describe it.

    python tools/lab/describe.py [--db .lab/lab.db] [--takes .lab/takes.db] [--workers N] [--limit N] [--refresh]

For each sound in lab.db (store.py) that is not INIT and not broken, its best copy is played three times:
notes 36, 60 and 84 at velocity 100, key down 2 s, then 2 s of release, with reverb off (a fresh host has
it off). Each take gets two things, written to .lab/takes.db:

  desc  a readable summary (JSON):
        measured directly on the clean render (the key-down and key-up times are known exactly):
          level_db, held_db (level at key-up re the peak), release_s (key-up to 40 dB down; None when the
          sound has died before key-up, or is still above that after RELEASE_MS: then release_long), brightness_st
          (mean centroid, semitones), movement_db (how much the spectrum changes while held), stereo
          (side_mid_db, lr_corr), voiced fraction
        from the sound-match analysis (tools/match/analyse.py), as estimates: amp_env (attack_s,
        decay_tau_s, sustain 0..1), filter guess (cutoff_hz, slope, lowpass), wave scores, LFO wobble
          (dest, rate_hz, depth)
        Not kept (test_wp3 found them unreliable on these renders, 9 Dec 2026): analyse.py's release_tau_s (at its
        30 s cap in 38 % of takes) and echo_ms (found in 3 % of percussive patches with the delay up). Delay and
        chorus are read from the bytes instead (DELAY LEVEL, MULTI-FX LEVEL).
  vec   a fixed-length float32 descriptor for similarity (WP4). Its layout is VEC_LAYOUT, stored in meta.

It also writes .lab/reports/sounds.md: the spread of the measures, and the sounds that are silent.

Nothing is kept of the audio: a take renders again, identically, in about 35 ms.

takes.db is separate from lab.db (which store.py rebuilds) and is keyed by the sound hash, so a run only does
the sounds it does not have yet. Its meta records the engine (a hash of the firmware sources the host is
built from): if the engine changes, the tool stops and asks for --refresh, so takes from two engines are never
mixed.

CLAP embeddings (proposal WP3) need PyTorch and a model download that this tool does not do: see embed.py.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import multiprocessing as mp
import sqlite3
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import analyse as A  # noqa: E402
import features as F  # noqa: E402
import jp_corpus as J  # noqa: E402
from engine_mvance import ROOT, MvanceEngine, build_host  # noqa: E402

PROBES: Tuple[Tuple[int, int], ...] = ((36, 100), (60, 100), (84, 100))   # (MIDI note, velocity)
GATE_MS = 2000              # ms: key held
RELEASE_MS = 2000           # ms: heard after key-up
ONSET_S = MvanceEngine.NOTE_ON_MS / 1000.0     # s: key down in every take
TOTAL_MS = MvanceEngine.NOTE_ON_MS + GATE_MS + RELEASE_MS
SILENT_PEAK = 1e-5          # linear: a take whose peak is below this (-100 dBFS) is silent
DESC_VERSION = 2            # bump when desc or vec change: takes.db then asks for --refresh
RELEASE_DROP_DB = 40.0      # dB: release_s is key-up to this far below the key-up level
DEAD_AT_KEYUP_DB = 40.0     # dB: a sound this far below its peak at key-up has no release to measure
N_TRACK = 40                # points each time track (loudness, centroid) is resampled to, over the take
# descriptor layout: (name, length). Units: dB for levels, semitones for centroid, as features.py gives them
VEC_LAYOUT: Tuple[Tuple[str, int], ...] = (
    ("mel_held_mean", F.MEL_BANDS),     # log-mel, mean over the held part
    ("mel_held_std", F.MEL_BANDS),      # its spread over time: movement (sweeps, LFO, evolving pads)
    ("mel_release_mean", F.MEL_BANDS),  # log-mel, mean over the release
    ("loudness", N_TRACK),              # D3 loudness track, resampled across the take
    ("centroid", N_TRACK),              # D4 centroid track (semitones), resampled
    ("harmonics", F.D7_NHARM),          # D7: level of harmonics 1..40 (dB)
    ("wobble", 3 * F.D6_N),             # D6: loudness / centroid / pitch track spectra 0.2..20 Hz
    ("stereo", 2),                      # D8: side/mid dB, L-R correlation
    ("level_db", 1),                    # the take's level before normalising
)
VEC_LEN = sum(n for _, n in VEC_LAYOUT)
ENGINE_SOURCES = ("firmware/src", "firmware/gen", "firmware/hal")   # what the host is built from

SCHEMA = """
CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS take (sha_sound TEXT, note INTEGER, vel INTEGER, silent INTEGER, desc TEXT, vec BLOB,
                                 PRIMARY KEY (sha_sound, note, vel));
"""


def engine_id(root: Path = ROOT) -> str:
    """A hash of every file the host engine is built from: takes from different engines are not mixed."""
    h = hashlib.sha1()
    for d in ENGINE_SOURCES:
        for p in sorted((root / d).rglob("*")):
            if p.is_file() and p.suffix in (".c", ".h"):
                h.update(p.relative_to(root).as_posix().encode())
                h.update(p.read_bytes())
    return h.hexdigest()[:16]


def _track(x: np.ndarray) -> np.ndarray:
    """A time track resampled to N_TRACK points (linear interpolation)."""
    if len(x) == 0:
        return np.full(N_TRACK, F.FLOOR_DB)
    return np.interp(np.linspace(0, len(x) - 1, N_TRACK), np.arange(len(x)), x)


def _num(x, nd: int = 3):
    """A JSON-ready value: floats (numpy too) rounded; None, bools, ints and strings as they are."""
    if isinstance(x, (bool, np.bool_)) or x is None or isinstance(x, str):
        return bool(x) if isinstance(x, np.bool_) else x
    if isinstance(x, (int, np.integer)):
        return int(x)
    return round(float(x), nd)


def describe_take(audio: np.ndarray, note: int) -> Tuple[Dict, Optional[np.ndarray]]:
    """One rendered take -> (readable summary, descriptor vector), or ({"silent": True}, None)."""
    if float(np.max(np.abs(audio))) < SILENT_PEAK:
        return {"silent": True}, None
    keyoff = ONSET_S + GATE_MS / 1000.0
    c = F.condition(audio, F.SR, onset_s=ONSET_S, keyoff_s=keyoff)
    f0 = F.midi_hz(note)
    f = F.features(c, f0=f0)
    ko = c["keyoff_s"]
    rate1 = F.SR / F.D1_HOP                            # D1 / D4 frames a second
    k1 = min(len(f["d1"]), int(ko * rate1))
    held, rel = f["d1"][:k1], f["d1"][k1:]
    rate5 = F.SR / F.D5_DECIM / F.D5_HOP
    v = f["d5v"][int(0.05 * rate5):int(ko * rate5)]
    vfrac = float(v.mean()) if len(v) else 0.0
    env = A.amp_envelope(A.smooth_db(f["d3"]), ko, c["mono"])
    flt = A.filter_fit(f["d7"], f0)
    gate4 = f["d4db"][:k1] > F.D4_GATE_DB
    d3 = f["d3"]                                        # 10 ms RMS frames, dB, from the onset
    k3 = min(len(d3), int(round(ko * 1000.0 / F.D3_MS)))
    peak = float(d3[:k3].max()) if k3 else F.FLOOR_DB
    at_ko = float(d3[max(0, k3 - 5):k3].max()) if k3 else F.FLOOR_DB   # the last 50 ms held
    release_s, release_long = None, False
    if at_ko > peak - DEAD_AT_KEYUP_DB:
        below = np.nonzero(d3[k3:] < at_ko - RELEASE_DROP_DB)[0]
        if len(below):
            release_s = round(float(below[0]) * F.D3_MS / 1000.0, 3)
        else:
            release_long = True
    env.pop("release_tau_s", None)                      # (unreliable here: see the module text)
    desc = {
        "silent": False,
        "level_db": round(-float(c["gain_db"]), 2),
        "held_db": round(at_ko - peak, 2),
        "release_s": release_s,
        "release_long": release_long,
        "amp_env": {k: _num(x, 4) for k, x in env.items()},
        "filter": {k: _num(x, 2) for k, x in flt.items()},
        "waves": {k: _num(x) for k, x in A.wave_scores(f["d7"], vfrac).items()},
        "voiced": round(vfrac, 3),
        "lfo": A.wobble(f["d6"]),
        "stereo": {"side_mid_db": round(float(f["d8"][0]), 2), "lr_corr": round(float(f["d8"][1]), 3)},
        "brightness_st": round(float(np.mean(f["d4"][:k1][gate4])), 2) if gate4.any() else None,
        "movement_db": round(float(np.mean(np.std(held, axis=0))), 2) if len(held) else 0.0,
    }
    if desc["lfo"]:
        desc["lfo"] = {k: _num(x) for k, x in desc["lfo"].items()}
    vec = np.concatenate([
        held.mean(axis=0) if len(held) else np.full(F.MEL_BANDS, F.FLOOR_DB),
        held.std(axis=0) if len(held) else np.zeros(F.MEL_BANDS),
        rel.mean(axis=0) if len(rel) else np.full(F.MEL_BANDS, F.FLOOR_DB),
        _track(f["d3"]), _track(f["d4"]), f["d7"][:F.D7_NHARM], np.ravel(f["d6"])[:3 * F.D6_N],
        f["d8"][:2], [desc["level_db"]],
    ]).astype(np.float32)
    assert len(vec) == VEC_LEN, (len(vec), VEC_LEN)
    return desc, vec


# --------------------------------------------------------------------------------------------- workers
_ENGINE: Optional[MvanceEngine] = None
_INIT: bytes = b""


def _worker_init(host: str) -> None:
    global _ENGINE, _INIT
    _ENGINE = MvanceEngine(host=Path(host))
    _INIT = bytes(_ENGINE.init_patch())


def _job(item: Tuple[str, bytes]) -> List[tuple]:
    """One sound: its three takes as rows for the take table."""
    sha, data = item
    patch = J.playable(data, _INIT)
    rows = []
    for note, vel in PROBES:
        audio = _ENGINE.render(patch, note, vel, GATE_MS, TOTAL_MS)
        desc, vec = describe_take(audio, note)
        rows.append((sha, note, vel, int(desc["silent"]), json.dumps(desc), None if vec is None else vec.tobytes()))
    return rows


def report(tk: sqlite3.Connection, lab: sqlite3.Connection, out: Path) -> None:
    """.lab/reports/sounds.md: what the takes say about the corpus, and the sounds that are silent."""
    names = {sha: name for sha, name in lab.execute("SELECT sha_sound, name FROM sound")}
    rows = [(sha, note, json.loads(d)) for sha, note, d in tk.execute("SELECT sha_sound, note, desc FROM take")]
    live = [(sha, n, d) for sha, n, d in rows if not d["silent"]]
    L = ["# Patch Lab WP3: the sounds as heard\n",
         f"{len({r[0] for r in rows})} sounds, {len(rows)} takes ({len(rows) - len(live)} silent). "
         f"Probes: notes {', '.join(str(n) for n, _ in PROBES)} at velocity {PROBES[0][1]}, held {GATE_MS} ms, "
         f"then {RELEASE_MS} ms of release.\n",
         "## At note 60\n", "| Measure | 10 % | 50 % | 90 % |", "|---|---|---|---|"]

    def pct(vals, label):
        v = np.array([x for x in vals if x is not None], dtype=float)
        if len(v):
            a, b, c = np.percentile(v, [10, 50, 90])
            L.append(f"| {label} ({len(v)}) | {a:.2f} | {b:.2f} | {c:.2f} |")
    d60 = [d for _, n, d in live if n == 60]
    pct([d["level_db"] for d in d60], "level, dB")
    pct([d["amp_env"].get("attack_s") for d in d60], "attack, s")
    pct([d["held_db"] for d in d60], "level at key-up re peak, dB")
    pct([d["release_s"] for d in d60], "release to -40 dB, s (measured ones)")
    pct([d["brightness_st"] for d in d60], "brightness (centroid), semitones")
    pct([d["movement_db"] for d in d60], "movement while held, dB")
    pct([d["stereo"]["side_mid_db"] for d in d60], "stereo side/mid, dB")
    L.append(f"\nRelease longer than the window: {sum(d['release_long'] for d in d60)}; "
             f"died before key-up: {sum(d['release_s'] is None and not d['release_long'] for d in d60)}.\n")
    silent: dict = {}
    for sha, n, d in rows:
        if d["silent"]:
            silent.setdefault(sha, []).append(n)
    L += ["## Silent takes\n", "Sounds with at least one silent take, and the notes that were silent.\n",
          "| Sound | Silent at |", "|---|---|"]
    for sha, ns in sorted(silent.items(), key=lambda kv: (-len(kv[1]), names.get(kv[0], ""))):
        L.append(f"| {names.get(sha) or '(no name)'} `{sha}` | {', '.join(map(str, sorted(ns)))} |")
    out.mkdir(parents=True, exist_ok=True)
    (out / "sounds.md").write_text("\n".join(L) + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--reports", type=Path, default=Path(".lab/reports"))
    ap.add_argument("--workers", type=int, default=max(1, mp.cpu_count()))
    ap.add_argument("--limit", type=int, default=0, help="at most this many sounds this run (0: all)")
    ap.add_argument("--refresh", action="store_true", help="drop every take and CLAP embedding (needed after an engine or "
                    "description change; then run embed.py again)")
    args = ap.parse_args()
    eid = engine_id()
    tk = sqlite3.connect(args.takes)
    tk.executescript(SCHEMA)
    old = tk.execute("SELECT value FROM meta WHERE key = 'engine'").fetchone()
    layout = json.dumps({"version": DESC_VERSION, "probes": PROBES, "gate_ms": GATE_MS, "release_ms": RELEASE_MS,
                         "vec": VEC_LAYOUT})
    old_layout = tk.execute("SELECT value FROM meta WHERE key = 'layout'").fetchone()
    if args.refresh:
        tk.execute("DELETE FROM take")
        if tk.execute("SELECT 1 FROM sqlite_master WHERE name = 'clap'").fetchone():
            tk.execute("DELETE FROM clap")      # (embed.py's CLAP embeddings were heard on the old engine too:
                                                #  they go with the takes, and embed.py makes them again)
    elif tk.execute("SELECT COUNT(*) FROM take").fetchone()[0] and (
            (old and old[0] != eid) or (old_layout and old_layout[0] != layout)):
        print("describe: the engine or the description changed since the takes were made; run with --refresh")
        return 2
    tk.executemany("INSERT OR REPLACE INTO meta VALUES (?,?)", [("engine", eid), ("layout", layout)])
    tk.commit()
    have = {r[0] for r in tk.execute("SELECT DISTINCT sha_sound FROM take")}
    lab = sqlite3.connect(args.db)
    todo = [(sha, data) for sha, data in lab.execute(
        "SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " WHERE NOT s.is_init AND NOT s.broken ORDER BY s.sha_sound") if sha not in have]
    if args.limit:
        todo = todo[:args.limit]
    if not todo:
        report(tk, lab, args.reports)
        print(f"describe: nothing to do ({len(have)} sounds already described); report in {args.reports}")
        return 0
    host = build_host(ROOT, args.takes.parent.resolve() / "mvance-host")   # (built once, shared by the workers)
    t0, done = time.time(), 0
    with mp.Pool(args.workers, initializer=_worker_init, initargs=(str(host),)) as pool:
        for rows in pool.imap_unordered(_job, todo, chunksize=8):
            tk.executemany("INSERT OR REPLACE INTO take VALUES (?,?,?,?,?,?)", rows)
            done += 1
            if done % 200 == 0:
                tk.commit()
                el = time.time() - t0
                print(f"  {done}/{len(todo)} sounds, {el:.0f} s, about {el / done * (len(todo) - done):.0f} s left",
                      flush=True)
    tk.commit()
    report(tk, lab, args.reports)
    n, silent = tk.execute("SELECT COUNT(*), SUM(silent) FROM take").fetchone()
    print(f"describe: {done} sounds rendered in {time.time() - t0:.0f} s; takes.db has {n} takes ({silent} silent)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
