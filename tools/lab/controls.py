# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab controls (design refresh, R1 / R4, 10 Dec): what a description asks for, as things that can be set and
checked - a category, sliders for measured attributes, and switches - instead of CLAP text alone.

  sliders   ATTRS: eight attributes measured on every render (describe.py, note 60), each shown as its corpus
            percentile, 0..1: 0.8 = "more than 80 % of the library". A slider is None when not set.
  switches  SWITCHES: mono, glide, supersaw, unison, chorus, flanger, phaser, delay; each True (on), False (off) or
            None (either). They are byte facts (tags.byte_tags), so they are set while a patch is generated
            (allowed values per parameter, g3model.sample's `allow`), not filtered afterwards.
  category  one of tags.VOCAB["category"] or None.

from_text() reads a description into controls with search.parse (its words and synonyms) and WORD_SLIDERS; the page
shows the result for editing. match() scores a render's measured attributes against the sliders: 1 - the mean
distance over the sliders that are set (1 = on target).
"""
from __future__ import annotations

import json
import sqlite3
import sys
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Callable, Dict, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import search as S  # noqa: E402
import tags as T  # noqa: E402

# --------------------------------------------------------------------------------------------- sliders
# attribute -> how it is read from a WP3 description (describe.py's desc JSON at note 60). Higher reads as "more".
ATTRS: Dict[str, Callable[[dict], float]] = {
    "brightness": lambda d: float(d.get("brightness_st") or 0.0),
    "attack": lambda d: float((d.get("amp_env") or {}).get("attack_s") or 0.0),
    "decay": lambda d: float((d.get("amp_env") or {}).get("decay_tau_s") or 0.0),
    "sustain": lambda d: float((d.get("amp_env") or {}).get("sustain") or 0.0),
    "release": lambda d: float(d.get("release_s") or 0.0),
    "movement": lambda d: float(d.get("movement_db") or 0.0),
    "wobble": lambda d: float((d.get("lfo") or {}).get("depth") or 0.0),
    "width": lambda d: float((d.get("stereo") or {}).get("side_mid_db") or -60.0),
}
ATTR_HELP = {"brightness": "dark to bright", "attack": "instant to slow fade-in", "decay": "short to long fall",
             "sustain": "fades out to holds", "release": "stops to long tail", "movement": "still to evolving",
             "wobble": "none to strong LFO", "width": "mono to wide"}

# tag -> slider targets (percentiles). A word moves the sliders it is about; the rest stay unset.
WORD_SLIDERS: Dict[Tuple[str, str], Dict[str, float]] = {
    ("timbre", "bright"): {"brightness": 0.8}, ("timbre", "dark"): {"brightness": 0.2},
    ("timbre", "warm"): {"brightness": 0.4}, ("timbre", "harsh"): {"brightness": 0.9},
    ("timbre", "thin"): {"width": 0.2}, ("timbre", "fat"): {"width": 0.8},
    ("motion", "static"): {"movement": 0.15, "wobble": 0.15}, ("motion", "evolving"): {"movement": 0.8},
    ("motion", "wobble"): {"wobble": 0.85}, ("motion", "sweep"): {"movement": 0.7},
    ("envelope", "plucky"): {"decay": 0.15, "sustain": 0.1}, ("envelope", "slow attack"): {"attack": 0.85},
    ("envelope", "sustained"): {"sustain": 0.8},
}

# --------------------------------------------------------------------------------------------- switches
# switch -> (parameter offset, values that mean "on"). MULTI-FX: type 61 picks the family, level 62 must be > 0.
MFX_TYPE, MFX_LEVEL, DLY_LEVEL = 61, 62, 66
MFX_FAMILY = {"chorus": range(0, 4), "flanger": range(4, 7), "phaser": range(7, 13)}
SWITCHES = ("mono", "glide", "supersaw", "unison", "chorus", "flanger", "phaser", "delay")
SIMPLE = {"mono": (71, {1}), "glide": (69, {1}), "supersaw": (30, {0}), "unison": (243, {1})}


@dataclass
class Controls:
    text: str = ""
    category: Optional[str] = None
    sliders: Dict[str, Optional[float]] = field(default_factory=lambda: {a: None for a in ATTRS})
    switches: Dict[str, Optional[bool]] = field(default_factory=lambda: {s: None for s in SWITCHES})
    read_as: List[str] = field(default_factory=list)            # the words recognised, for the page
    words: List[dict] = field(default_factory=list)             # each: {"phrase", "source", "sets"} (vocab.py)
    unknown: List[str] = field(default_factory=list)            # words not understood: to teach (V2)

    def to_json(self) -> dict:
        return asdict(self)

    @staticmethod
    def from_json(d: dict) -> "Controls":
        c = Controls(str(d.get("text", ""))[:300])
        cat = d.get("category")
        c.category = cat if cat in T.VOCAB["category"] else None
        for a in ATTRS:
            v = (d.get("sliders") or {}).get(a)
            c.sliders[a] = None if v is None else min(max(float(v), 0.0), 1.0)
        for s in SWITCHES:
            v = (d.get("switches") or {}).get(s)
            c.switches[s] = None if v is None else bool(v)
        c.read_as = [str(x) for x in d.get("read_as", [])][:40]
        c.words = [w for w in d.get("words", []) if isinstance(w, dict)][:40]
        c.unknown = [str(x) for x in d.get("unknown", [])][:40]
        return c

    def set_sliders(self) -> Dict[str, float]:
        return {a: v for a, v in self.sliders.items() if v is not None}

    def query(self) -> "S.Query":
        """The same controls as a search.Query (for the code that still reads one: search filters, G2, Judge)."""
        q = S.Query(self.text)
        if self.category:
            q.want["category"] = {self.category}
        for s, v in self.switches.items():
            if v is None:
                continue
            ax = "effects" if s in ("chorus", "flanger", "phaser", "delay") else "voice"
            (q.want if v else q.avoid).setdefault(ax, set()).add(s)
        q.matched = list(self.read_as)
        return q


def from_text(text: str, user_words: Optional[Dict[str, dict]] = None) -> Controls:
    """A description read into controls through the vocabulary (vocab.py: the built-in words, then Kris's own): its
    category, the sliders its words set (averaged where several set one), its switches; and the words it did not
    know. (WORD_SLIDERS, the first mapping from G0's tags, is kept for the code that still reads tags.)"""
    import vocab as V
    found, unknown = V.read(text, user_words)
    cat, sliders, sw = V.combine(found)
    c = Controls(text=text, read_as=[p for p, _, _ in found], unknown=unknown)
    c.category = cat if cat in T.VOCAB["category"] else None
    for a, v in sliders.items():
        if a in c.sliders:
            c.sliders[a] = min(max(float(v), 0.0), 1.0)
    for s_, v in sw.items():
        if s_ in c.switches:
            c.switches[s_] = bool(v)
    c.words = [{"phrase": p, "source": src, "sets": {k: v for k, v in (
        [("category", st.get("category"))] + list((st.get("sliders") or {}).items())
        + list((st.get("switches") or {}).items())) if v is not None}} for p, st, src in found]
    return c


# --------------------------------------------------------------------------------------------- constraints
def allowed(c: Controls, params: List[dict]) -> Dict[int, set]:
    """Switches as the values each affected parameter may take: {offset: allowed values}. Empty: no constraint."""
    out: Dict[int, set] = {}
    rng = {p["offset"]: set(range(p["min"], p["max"] + 1)) for p in params}

    def limit(off: int, vals: set) -> None:
        if off in rng:
            out[off] = (out.get(off, rng[off]) & vals) or out.get(off, rng[off])   # never empty: keep the previous

    for s, (off, on) in SIMPLE.items():
        v = c.switches.get(s)
        if v is not None and off in rng:
            limit(off, on if v else rng[off] - on)
    fx_on = [f for f in MFX_FAMILY if c.switches.get(f)]
    fx_off = [f for f in MFX_FAMILY if c.switches.get(f) is False]
    if fx_on:                                                   # (the first asked for wins: one MULTI-FX at a time)
        limit(MFX_TYPE, set(MFX_FAMILY[fx_on[0]]))
        limit(MFX_LEVEL, set(range(1, 128)))
    elif len(fx_off) == len(MFX_FAMILY):
        limit(MFX_LEVEL, {0})
    elif fx_off:
        limit(MFX_TYPE, rng.get(MFX_TYPE, set()) - set().union(*(set(MFX_FAMILY[f]) for f in fx_off)))
    if c.switches.get("delay") is not None:
        limit(DLY_LEVEL, set(range(1, 128)) if c.switches["delay"] else {0})
    return out


def satisfies(patch: bytes, c: Controls) -> bool:
    """The patch's bytes agree with every switch that is set."""
    have = {t for _, t in T.byte_tags(patch)}
    return all((s in have) == v for s, v in c.switches.items() if v is not None)


# --------------------------------------------------------------------------------------------- attributes
class Attributes:
    """The corpus's measured attributes, for percentiles: built once from takes.db (note 60, not silent)."""

    def __init__(self, takes: sqlite3.Connection) -> None:
        rows = [(s, json.loads(d)) for s, d in takes.execute(
            "SELECT sha_sound, desc FROM take WHERE note = 60 AND NOT silent")]
        self.sha = [s for s, _ in rows]
        self.raw = np.array([[f(d) for f in ATTRS.values()] for _, d in rows], dtype=np.float64)
        self.sorted = np.sort(self.raw, axis=0)
        self.pct = np.column_stack([self.percentile_col(self.raw[:, j], j) for j in range(len(ATTRS))])
        self.row = {s: i for i, s in enumerate(self.sha)}

    def percentile_col(self, v: np.ndarray, j: int) -> np.ndarray:
        col = self.sorted[:, j]
        lo, hi = np.searchsorted(col, v, "left"), np.searchsorted(col, v, "right")
        return (lo + hi) / 2.0 / len(col)                      # ties share the middle of their run

    def of_desc(self, desc: dict) -> np.ndarray:
        """A new render's attributes as percentiles."""
        v = np.array([f(desc) for f in ATTRS.values()])
        return np.array([self.percentile_col(v[j:j + 1], j)[0] for j in range(len(ATTRS))])

    def of_sound(self, sha: str) -> Optional[np.ndarray]:
        i = self.row.get(sha)
        return None if i is None else self.pct[i]


def match(pct: np.ndarray, c: Controls) -> Optional[float]:
    """1 - mean |measured - target| over the sliders that are set; None if none is set."""
    keys = list(ATTRS)
    d = [abs(pct[keys.index(a)] - v) for a, v in c.set_sliders().items()]
    return None if not d else 1.0 - float(np.mean(d))


# --------------------------------------------------------------------------------------------- the library, by controls
ATTR_W, CLAP_W = 1.0, 0.5   # as g3gen: mostly the sliders, CLAP's cosine to the text a lighter second opinion


def search_library(searcher: "S.Searcher", attrs: Attributes, c: Controls, n: int, pref=None,
                   clap_of: Optional[Callable[[str], Optional[np.ndarray]]] = None) -> Tuple["S.Query", List[dict]]:
    """G1 under the controls: the category and switches filter (search.passes), the sliders rank (their stored
    measured attributes, no render needed), CLAP's cosine to the text adds; one result per family."""
    q = c.query()
    q.text = c.text or (c.category or "synthesizer") + " sound"
    cos = S.text_cosines(searcher.tk, searcher.enc, q.text, searcher.model)
    scored = []
    for s, x in searcher.sounds.items():
        if s not in cos or not S.passes(x, q):
            continue
        pct = attrs.of_sound(s)
        mt = None if pct is None else match(pct, c)
        score = cos[s] if mt is None else ATTR_W * mt + CLAP_W * cos[s]
        if pref is not None and pct is not None:        # step 2: Kris's taste, once it predicts better than guessing
            score += pref.bonus({a: float(v) for a, v in zip(ATTRS, pct)}, c.sliders,
                                clap_of(s) if clap_of else None)
        scored.append({"sha": s, "score": score, "cosine": cos[s], "match": mt, "matched": [],
                       "attributes": None if pct is None else {a: round(float(v), 3) for a, v in zip(ATTRS, pct)}})
    scored.sort(key=lambda r: (-r["score"], r["sha"]))
    out, seen = [], set()
    for r in scored:
        f = searcher.sounds[r["sha"]].family
        if f is not None and f in seen:
            continue
        if f is not None:
            seen.add(f)
        out.append(r)
        if len(out) == n:
            break
    return q, out
