# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab vocabulary (V1 + V2, Kris 10 Dec: "there are a lot more ways to describe the sounds that I want, thinking
like lush bright strings"): words and phrases as settings of the controls (controls.py) - a category, slider targets
(percentiles 0..1), switches.

  V1  BUILT_IN: about 150 synth words and phrases. A word sets only what it is about; the rest stay unset.
  V2  Kris's own words: .lab/words.json, {word: {"category", "sliders", "switches"}}, saved from the page ("Save as
      a word": the controls as they stand) and tuned by his nudges (feedback.py). A word of his own replaces a
      built-in one of the same spelling.

read() finds the longest phrases first, left to right, and returns what each recognised word sets; words it does not
know come back as `unknown` (the page shows them greyed: a word to teach). When several words set the same slider,
their targets are averaged; his own words are applied after the built-in ones and win.
"""
from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Dict, List, Optional, Tuple

# sliders: brightness attack decay sustain release movement wobble width (controls.ATTRS), as percentiles
# switches: mono glide supersaw unison chorus flanger phaser delay (controls.SWITCHES)


def W(cat: Optional[str] = None, sw: Optional[Dict[str, bool]] = None, pk: Optional[Dict[str, str]] = None,
      **sliders: float) -> dict:
    """A word's setting: category, slider targets, switches, pickers (controls.PICKS: osc1 / osc2 / filter / slope)."""
    return {"category": cat, "sliders": sliders, "switches": sw or {}, "picks": pk or {}}


BUILT_IN: Dict[str, dict] = {
    # ---- categories (and their plurals and habits)
    **{w: W("pad") for w in ("pad", "pads", "atmosphere", "texture", "soundscape", "bed")},
    **{w: W("bass") for w in ("bass", "basses", "bassline", "sub", "sub bass", "low end")},
    **{w: W("lead") for w in ("lead", "leads", "solo", "melody", "line")},
    **{w: W("strings") for w in ("string", "strings", "ensemble strings", "orchestral", "violins", "cello")},
    **{w: W("brass") for w in ("brass", "horn", "horns", "trumpet", "brassy")},
    **{w: W("keys") for w in ("keys", "piano", "electric piano", "ep", "organ", "rhodes", "clav")},
    **{w: W("pluck") for w in ("pluck", "plucks", "plucked", "harp", "guitar")},
    **{w: W("bell") for w in ("bell", "bells", "chime", "chimes", "mallet", "marimba", "glockenspiel")},
    **{w: W("arp") for w in ("arp", "arpeggio", "arpeggiated", "sequence", "sequenced")},
    **{w: W("stab") for w in ("stab", "stabs", "hit", "chord stab", "rave stab")},
    **{w: W("fx") for w in ("fx", "effect", "noise", "riser", "sweep fx", "sci-fi", "scifi")},
    **{w: W("perc") for w in ("perc", "percussion", "drum", "kick", "snare", "hat", "zap")},
    **{w: W("vox") for w in ("vox", "voice", "choir", "vocal", "ahh", "ooh")},
    # ---- brightness
    "bright": W(brightness=0.8), "very bright": W(brightness=0.92), "brilliant": W(brightness=0.85),
    "airy": W(brightness=0.8, width=0.7), "crisp": W(brightness=0.8, attack=0.2), "sparkly": W(brightness=0.88),
    "shimmer": W(brightness=0.85, movement=0.65, sw={"chorus": True}), "shimmering": W(brightness=0.85, movement=0.65),
    "glassy": W(brightness=0.85, sustain=0.6), "sizzling": W(brightness=0.92), "fizzy": W(brightness=0.9),
    "open": W(brightness=0.75), "clear": W(brightness=0.7), "present": W(brightness=0.7),
    "dark": W(brightness=0.2), "very dark": W(brightness=0.08), "dull": W(brightness=0.2), "muffled": W(brightness=0.12),
    "murky": W(brightness=0.15, movement=0.5), "closed": W(brightness=0.2), "mellow": W(brightness=0.35),
    "soft": W(brightness=0.35, attack=0.55), "smooth": W(brightness=0.4, movement=0.35), "round": W(brightness=0.35),
    "warm": W(brightness=0.4, width=0.6), "deep": W(brightness=0.25), "subby": W(brightness=0.15),
    "harsh": W(brightness=0.9), "gritty": W(brightness=0.75), "nasty": W(brightness=0.85), "aggressive": W(
        brightness=0.85, attack=0.1), "raw": W(brightness=0.7, sw={"chorus": False}), "edgy": W(brightness=0.8),
    "cold": W(brightness=0.75, width=0.4), "thin": W(width=0.2, brightness=0.6), "nasal": W(brightness=0.6),
    "hollow": W(brightness=0.5), "woody": W(brightness=0.35, decay=0.3),
    # ---- size and space
    "lush": W(width=0.85, sustain=0.8, release=0.7, movement=0.55, sw={"chorus": True}),
    "wide": W(width=0.85), "very wide": W(width=0.95), "stereo": W(width=0.8), "huge": W(width=0.9, sustain=0.8),
    "big": W(width=0.8), "massive": W(width=0.9), "fat": W(width=0.8), "phat": W(width=0.8), "thick": W(width=0.75),
    "full": W(width=0.75, sustain=0.75), "rich": W(width=0.75, movement=0.55), "dense": W(width=0.75),
    "narrow": W(width=0.15), "mono sounding": W(width=0.1), "small": W(width=0.25), "tight": W(width=0.3, decay=0.3,
                                                                                               release=0.2),
    "focused": W(width=0.3), "intimate": W(width=0.3, brightness=0.4),
    "spacious": W(width=0.85, release=0.8, sw={"delay": True}), "ambient": W(width=0.8, release=0.85, attack=0.6),
    "cinematic": W(width=0.85, attack=0.6, release=0.8, movement=0.6), "epic": W(width=0.9, sustain=0.85,
                                                                                release=0.75),
    "dreamy": W(width=0.8, attack=0.6, release=0.8, brightness=0.55, sw={"chorus": True}),
    "ethereal": W(width=0.85, attack=0.7, release=0.85, brightness=0.7), "heavenly": W(width=0.85, attack=0.6,
                                                                                         brightness=0.75),
    "distant": W(brightness=0.3, release=0.8, sw={"delay": True}), "echoey": W(release=0.75, sw={"delay": True}),
    "dry": W(sw={"chorus": False, "flanger": False, "phaser": False, "delay": False}), "in your face": W(width=0.4, attack=0.1, brightness=0.75),
    # ---- envelope
    "plucky": W(decay=0.15, sustain=0.1), "short": W(decay=0.2, sustain=0.15, release=0.2),
    "staccato": W(decay=0.15, sustain=0.1, release=0.15), "snappy": W(attack=0.05, decay=0.15, sustain=0.1),
    "punchy": W(attack=0.05, decay=0.3, sustain=0.4), "percussive": W(attack=0.05, decay=0.2, sustain=0.1),
    "clicky": W(attack=0.02, decay=0.1), "hard": W(attack=0.05), "sharp": W(attack=0.05, brightness=0.7),
    "slow attack": W(attack=0.85), "slow": W(attack=0.75, release=0.7), "swell": W(attack=0.85),
    "swells": W(attack=0.85), "swelling": W(attack=0.85), "fade in": W(attack=0.85), "bowed": W(attack=0.7,
                                                                                                sustain=0.8),
    "gentle": W(attack=0.6, brightness=0.4), "soft attack": W(attack=0.65), "fast attack": W(attack=0.05),
    "sustained": W(sustain=0.85), "held": W(sustain=0.85), "long": W(sustain=0.8, release=0.75),
    "drone": W(sustain=0.9, attack=0.6, release=0.8), "droning": W(sustain=0.9, release=0.8),
    "long release": W(release=0.85), "long tail": W(release=0.9), "tail": W(release=0.75), "ringing": W(
        release=0.8, decay=0.7), "short release": W(release=0.15), "decaying": W(decay=0.5, sustain=0.2),
    "organ like": W(attack=0.05, sustain=0.95, release=0.2),
    # ---- movement
    "static": W(movement=0.15, wobble=0.15), "still": W(movement=0.15), "steady": W(movement=0.2),
    "evolving": W(movement=0.8), "moving": W(movement=0.75), "animated": W(movement=0.75), "morphing": W(
        movement=0.85), "alive": W(movement=0.7), "breathing": W(movement=0.7, attack=0.5), "organic": W(
        movement=0.65, brightness=0.45), "sweeping": W(movement=0.8), "sweep": W(movement=0.75),
    "filter sweep": W(movement=0.8), "pulsing": W(wobble=0.75, movement=0.6), "throbbing": W(wobble=0.8),
    "wobble": W(wobble=0.85), "wobbly": W(wobble=0.85), "wub": W(wobble=0.9), "vibrato": W(wobble=0.65),
    "tremolo": W(wobble=0.7), "warbly": W(wobble=0.7, movement=0.6), "modulated": W(movement=0.7, wobble=0.6),
    "swirling": W(movement=0.8, sw={"phaser": True}), "swirly": W(movement=0.8, sw={"phaser": True}),
    "watery": W(movement=0.7, sw={"chorus": True}), "jet": W(movement=0.75, sw={"flanger": True}),
    # ---- voicing and effects
    "detuned": W(width=0.8, sw={"supersaw": True}), "supersaw": W(width=0.8, sw={"supersaw": True}),
    "hoover": W(width=0.85, sw={"supersaw": True, "glide": True}), "trance": W(width=0.8, brightness=0.7,
                                                                                sw={"supersaw": True}),
    "unison": W(width=0.8, sw={"unison": True}), "stacked": W(width=0.8, sw={"unison": True}),
    "mono": W(sw={"mono": True}), "monophonic": W(sw={"mono": True}), "poly": W(sw={"mono": False}),
    "polyphonic": W(sw={"mono": False}), "glide": W(sw={"glide": True}), "portamento": W(sw={"glide": True}),
    "sliding": W(sw={"glide": True}), "acid": W(brightness=0.7, decay=0.3, sw={"mono": True, "glide": True}),
    "303": W(brightness=0.7, decay=0.3, sw={"mono": True, "glide": True}),
    "chorus": W(sw={"chorus": True}), "chorused": W(sw={"chorus": True}), "ensemble": W(width=0.8,
                                                                                         sw={"chorus": True}),
    "flanger": W(sw={"flanger": True}), "flanged": W(sw={"flanger": True}), "phaser": W(sw={"phaser": True}),
    "phased": W(sw={"phaser": True}), "delay": W(sw={"delay": True}), "echo": W(sw={"delay": True}),
    "echoes": W(sw={"delay": True}),
    # ---- structure (13 Dec: the bytes say exactly; controls.SWITCHES / PICKS)
    "sync": W(sw={"sync": True}), "synced": W(sw={"sync": True}), "hard sync": W(sw={"sync": True}),
    "sync lead": W("lead", sw={"sync": True}), "osc sync": W(sw={"sync": True}),
    "x-mod": W(sw={"xmod": True}), "xmod": W(sw={"xmod": True}), "cross mod": W(sw={"xmod": True}),
    "cross modulation": W(sw={"xmod": True}), "fm": W(sw={"xmod": True}), "metallic": W(brightness=0.75,
                                                                                    sw={"ring": True}),
    "ring": W(sw={"ring": True}), "ring mod": W(sw={"ring": True}), "ring modulation": W(sw={"ring": True}),
    "ring modulated": W(sw={"ring": True}), "clangy": W(sw={"ring": True}), "noisy": W(sw={"noise": True}),
    "breathy": W(sw={"noise": True}, attack=0.5), "pwm": W(pk={"osc1": "SQR (PWM)"}), "square": W(
        pk={"osc1": "SQR (PWM)"}), "pulse": W(pk={"osc1": "SQR (PWM)"}), "saw": W(pk={"osc1": "SAW"}),
    "sawtooth": W(pk={"osc1": "SAW"}), "triangle": W(pk={"osc1": "TRIANGLE"}), "sine": W(pk={"osc1": "SINE"}),
    "pure": W(pk={"osc1": "SINE"}, brightness=0.3), "feedback": W(pk={"osc1": "FEEDBACK OSC"}),
    "hypersaw": W(width=0.85, pk={"osc1": "HYPERSAW"}), "wavetable": W(pk={"osc1": "WT"}),
    "highpass": W(pk={"filter": "HPF"}), "high pass": W(pk={"filter": "HPF"}), "hpf": W(pk={"filter": "HPF"}),
    "bandpass": W(pk={"filter": "BPF"}), "band pass": W(pk={"filter": "BPF"}), "bpf": W(pk={"filter": "BPF"}),
    "lowpass": W(pk={"filter": "LPF"}), "low pass": W(pk={"filter": "LPF"}), "moog": W(pk={"filter": "MOOG"}),
    "ladder": W(pk={"filter": "MOOG"}), "diode": W(pk={"filter": "DIODE"}), "ms-20": W(pk={"filter": "MS-20"}),
    "ms20": W(pk={"filter": "MS-20"}), "sh-101": W(pk={"filter": "SH-101"}), "101": W(pk={"filter": "SH-101"}),
    "24db": W(pk={"slope": "-24dB/oct"}), "12db": W(pk={"slope": "-12dB/oct"}),
    # ---- era and style (rough, as a starting point: tune them with nudges or your own words)
    "vintage": W(brightness=0.4, movement=0.55, sw={"chorus": True}), "retro": W(brightness=0.45,
                                                                                 sw={"chorus": True}),
    "analog": W(brightness=0.45, movement=0.5), "analogue": W(brightness=0.45, movement=0.5),
    "80s": W(brightness=0.65, width=0.75, sw={"chorus": True}), "90s": W(brightness=0.7, width=0.8),
    "digital": W(brightness=0.75, movement=0.3), "modern": W(brightness=0.75, width=0.75),
    "lofi": W(brightness=0.25), "lo-fi": W(brightness=0.25), "dirty": W(brightness=0.7), "clean": W(movement=0.3),
    "sad": W(brightness=0.35, attack=0.6), "melancholic": W(brightness=0.35, attack=0.6, release=0.75),
    "happy": W(brightness=0.7), "uplifting": W(brightness=0.75, width=0.8), "dark and moody": W(brightness=0.2,
                                                                                                 movement=0.6),
    "eerie": W(brightness=0.4, movement=0.75, wobble=0.5), "spooky": W(brightness=0.35, movement=0.75),
    "funky": W(attack=0.05, decay=0.3, brightness=0.65), "dub": W(brightness=0.3, sw={"delay": True}),
    "techno": W(brightness=0.6, decay=0.35), "house": W(brightness=0.6), "ambient pad": W("pad", width=0.85,
                                                                                         attack=0.7, release=0.85),
}

STOPWORDS = {"a", "an", "the", "with", "and", "of", "some", "bit", "little", "very", "quite", "sound", "sounds",
             "like", "that", "is", "it", "in", "on", "for", "to", "but", "too", "not", "no", "without", "more",
             "less", "kind", "sort", "type", "patch", "synth", "really", "slightly", "lots", "lot", "plus", "or",
             "something", "which", "has", "have", "its", "my", "i", "want", "please", "make", "me"}
_TOKEN = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)?")


def load_user(path: Optional[Path]) -> Dict[str, dict]:
    if not path or not path.exists():
        return {}
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return {str(k).lower(): v for k, v in d.items() if isinstance(v, dict)}


def save_user(path: Path, words: Dict[str, dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(dict(sorted(words.items())), indent=1), encoding="utf-8")
    tmp.replace(path)                                   # (never a half-written file)


def read(text: str, user: Optional[Dict[str, dict]] = None) -> Tuple[List[Tuple[str, dict, str]], List[str]]:
    """The description's recognised phrases [(phrase, setting, "mine" | "built-in")] and its unknown words, by the
    longest phrase first. "no X" / "without X" before a switch word turns that switch off."""
    user = user or {}
    table = {**BUILT_IN, **user}
    longest = max(len(p.split()) for p in table)
    words = _TOKEN.findall(text.lower())
    found: List[Tuple[str, dict, str]] = []
    unknown: List[str] = []
    i, neg = 0, False
    while i < len(words):
        for n in range(min(longest, len(words) - i), 0, -1):
            ph = " ".join(words[i:i + n])
            if ph in table:
                st = table[ph]
                if neg and st.get("switches"):          # "no chorus": the switches this word sets, off
                    st = {"category": None, "sliders": {}, "switches": {k: False for k in st["switches"]}}
                found.append((("no " if neg else "") + ph, st, "mine" if ph in user else "built-in"))
                i += n
                neg = neg and bool(st.get("switches"))    # ("no chorus or delay": carries on over switch words)
                break
        else:
            w = words[i]
            if w in ("no", "without", "not"):
                neg = True
            elif w not in STOPWORDS and not w.isdigit():
                unknown.append(w)
                neg = False
            i += 1
    return found, unknown


def combine(found: List[Tuple[str, dict, str]]) -> Tuple[Optional[str], Dict[str, float], Dict[str, bool]]:
    """One category (the first named), each slider the mean of the words setting it (his own words win outright),
    switches (the last word wins)."""
    cat = next((st.get("category") for _, st, _ in found if st.get("category")), None)
    built: Dict[str, List[float]] = {}
    mine: Dict[str, List[float]] = {}
    sw: Dict[str, bool] = {}
    for _, st, src in found:
        for a, v in (st.get("sliders") or {}).items():
            if v is not None:
                (mine if src == "mine" else built).setdefault(a, []).append(float(v))
        for s, v in (st.get("switches") or {}).items():
            if v is not None:
                sw[s] = bool(v)
    sliders = {a: sum(v) / len(v) for a, v in built.items()}
    sliders.update({a: sum(v) / len(v) for a, v in mine.items()})
    return cat, sliders, sw


def combine_picks(found: List[Tuple[str, dict, str]]) -> Dict[str, str]:
    """The pickers the words set (the last word wins)."""
    out: Dict[str, str] = {}
    for _, st, _ in found:
        out.update({k: v for k, v in (st.get("picks") or {}).items() if v})
    return out
