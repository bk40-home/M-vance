# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab previews (P2, Kris 10 Dec: "the demo notes kills it, for a pad I get the 1st note then a drop"): what a
result plays on the page - a short phrase that suits its category, about 5 s, rendered in one take
(engine_mvance.render_events), instead of the single note 60 the measurements use.

  pad / strings / brass / vox      a held four-note chord (Cmaj7, C3..B3), 3 s, then its release
  bass                             a two-bar sixteenth riff around C2
  lead                             a short melody around C4
  pluck / arp / keys / bell / stab an arpeggio in eighths around C4
  perc / fx / unknown              note 60 held 2 s (as before)
Every phrase leaves at least 2 s after its last key-up for release and delay tails.
The measurements (WP3, CLAP, the sliders) still use the single note: only what is heard on the page changes.
"""
from __future__ import annotations

from typing import List, Optional, Tuple

START = 300                 # ms: the first key-down (engine_mvance.NOTE_ON_MS: the patch has loaded)
TAIL = 2000                 # ms after the last key-up
VEL = 100

Event = Tuple[int, int, int, int]                   # (ms, note, velocity, length ms)


def _seq(notes: List[int], step: int, gate: int) -> List[Event]:
    return [(START + i * step, n, VEL, gate) for i, n in enumerate(notes)]


PHRASES = {
    "chord": [(START, n, VEL, 3000) for n in (48, 52, 55, 59)],
    "bass": _seq([36, 36, 48, 36, 39, 36, 43, 41] * 2, 125, 100),
    "lead": _seq([60, 63, 65, 67, 70, 67, 65, 63, 60], 250, 230),
    "arp": _seq([60, 64, 67, 72, 76, 72, 67, 64], 250, 120),
    "note": [(START, 60, VEL, 2000)],
}
BY_CATEGORY = {"pad": "chord", "strings": "chord", "brass": "chord", "vox": "chord", "bass": "bass", "lead": "lead",
               "pluck": "arp", "arp": "arp", "keys": "arp", "bell": "arp", "stab": "arp"}


def phrase(category: Optional[str]) -> Tuple[str, List[Event], int]:
    """(phrase name, events, total ms) for a category (None or unknown: one held note)."""
    name = BY_CATEGORY.get(category or "", "note")
    ev = PHRASES[name]
    end = max(ms + length for ms, _, _, length in ev)
    return name, ev, end + TAIL


def render(engine, patch: bytes, category: Optional[str]):
    """The preview audio for a patch: float32 (frames, 2), 44.1 kHz."""
    _, ev, total = phrase(category)
    return engine.render_events(patch, ev, total)
