# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP2: dead-parameter masking. A byte is dead when no note, at rest, can hear it in this patch.

    masked, fired = mask(patch_bytes)       # fired: the names of the rules that applied
    sha_dead(patch_bytes)                   # the D2 identity: the hash of the masked sound bytes

Two patches with the same D2 hash sound the same when played with no controller moved: what differs
between them is only in bytes that this patch never uses (a delay time with the delay level at 0, an LFO
with every depth at 0, and so on). Masking sets each dead byte to one fixed value, so those differences
disappear from the hash.

Every rule is taken from the M-vance engine (firmware/src/mv_voice.c, read 9 Dec 2026), which follows the
JP-8000 manual. The line numbers are noted beside each rule. A rule only uses a parameter's value if that
value cannot move while the note plays: its CONTROL morph offset is neutral (127) and, if velocity is on
(VELO SW, byte 155), its VELOCITY offset is neutral too (see `fixed`).

Each rule is checked by rendering both patches (test_wp2.py). A rule that fails there is wrong and is
reported, never quietly relaxed.

The rules assume every byte is in range. A patch with out-of-range values (jp_corpus.out_of_range; 28 in
Kris's corpus, from shifted data) is played by the firmware only after mv_patch_sanitize has changed it (a WAVE
of 9 becomes WT with TABLE 1, for one), so its D2 hash is not meaningful: store.py marks those patches.
"""
from __future__ import annotations

import hashlib
from typing import Dict, List, Set, Tuple

NAME_END = 16               # bytes 0..15: the name
SOUND_END = 239             # bytes 16..238: shared by JP-8000 and JP-8080
EXTRA = (243, 244, 245)     # JP-8080 bytes that change the sound: UNISON, UNISON DETUNE, PATCH GAIN
EXTRA_DEF = {243: 0, 244: 10, 245: 0}   # a JP-8000 patch (no such bytes) plays as these values
NEUTRAL = 127               # a morph offset of 127 (two 7-bit bytes 0, 127) moves nothing

# The 40 morph-able parameters: (the byte it moves, its CONTROL offset, its VELOCITY offset).
# Copied from mv_voice.c MORPH[] (lines 96..110).
MORPH: List[Tuple[int, int, int]] = [
    (17, 74, 156), (18, 76, 158), (19, 78, 160), (22, 80, 162), (23, 82, 164), (25, 84, 166), (26, 86, 168),
    (27, 88, 170), (28, 90, 172), (29, 92, 174), (31, 94, 176), (32, 96, 178), (35, 98, 180), (36, 100, 182),
    (37, 102, 184), (38, 104, 186), (41, 106, 188), (42, 108, 190), (43, 110, 192), (44, 112, 194),
    (45, 114, 196), (46, 116, 198), (47, 118, 200), (48, 120, 202), (49, 122, 204), (50, 124, 206),
    (51, 126, 208), (52, 128, 210), (53, 130, 212), (54, 132, 214), (55, 134, 216), (56, 136, 218),
    (57, 138, 220), (59, 140, 222), (60, 142, 224), (62, 144, 226), (64, 146, 228), (65, 148, 230),
    (66, 150, 232), (70, 153, 234),
]
MORPH_OF: Dict[int, Tuple[int, int]] = {at: (c, v) for at, c, v in MORPH}

# byte offsets (tools/mvance-params.yaml)
LFO1_WAVE, LFO1_RATE, LFO1_FADE, LFO2_RATE, LFO2_DSEL = 16, 17, 18, 19, 20
RING, XMOD, BALANCE, MOD_DEST, OSC_LFO1, PITCH_LFO2 = 21, 22, 23, 24, 25, 26
PENV_DEPTH, PENV_A, PENV_D = 27, 28, 29
OSC1_WAVE, OSC1_C1, OSC1_C2 = 30, 31, 32
OSC2_WAVE, OSC2_SYNC, OSC2_RANGE, OSC2_FINE, OSC2_C1, OSC2_C2 = 33, 34, 35, 36, 37, 38
FLT_LFO1, FLT_LFO2, FENV_DEPTH, FENV_A, FENV_D, FENV_S, FENV_R = 44, 45, 46, 47, 48, 49, 50
AMP_LFO1, AMP_LFO2, PAN_MODE = 52, 53, 58
MFX_TYPE, MFX_LEVEL, DLY_TYPE, DLY_TIME, DLY_FBK, DLY_LEVEL = 61, 62, 63, 64, 65, 66
PORTA_SW, PORTA_TIME, MONO, LEGATO = 69, 70, 71, 72
VELO_SW, V_FIRST, V_LAST = 155, 156, 235      # VELOCITY offsets: bytes 156..235 (40 x 2)
IND_BYTES = (236, 237, 238)                   # morph indicator switches: panel display only
OSC1_TABLE, OSC2_TABLE, UNISON, UNISON_DET = 246, 247, 243, 244
OSC1_WT, OSC2_WT = 8, 5                       # WAVE values that read the TABLE byte (M-vance's own waves)
OWN_OSC1 = (0, 3)                             # SUPER SAW, FEEDBACK OSC: no SYNC, no X-MOD (mv_voice.c 755)
# CTRL2 is an LFO1 depth for these waves (mv_voice.c OSC1_C2LFO / OSC2_C2LFO, lines 65..66)
OSC1_C2LFO = (0, 1, 0, 0, 1, 1, 1, 0, 1)
OSC2_C2LFO = (1, 1, 1, 0, 0, 1)


def _b(d: bytes, i: int) -> int:
    """Byte i, or the value a JP-8000 patch plays for the JP-8080 extras it does not carry."""
    return d[i] if i < len(d) else EXTRA_DEF.get(i, 0)


def _morph(d: bytes, off: int) -> int:
    return (_b(d, off) << 7) | _b(d, off + 1) if off + 1 < len(d) else NEUTRAL


def fixed(d: bytes, at: int) -> bool:
    """True when parameter `at` plays its own byte: no CONTROL offset, and no VELOCITY offset if velocity is on."""
    if at not in MORPH_OF:
        return True
    c, v = MORPH_OF[at]
    return _morph(d, c) == NEUTRAL and (_b(d, VELO_SW) == 0 or _morph(d, v) == NEUTRAL)


def at_rest(d: bytes, at: int, value: int) -> bool:
    """Parameter `at` is `value` and stays there while a note plays."""
    return _b(d, at) == value and fixed(d, at)


def dead_bytes(d: bytes) -> Tuple[Set[int], List[str]]:
    """-> (the dead parameter bytes of patch d, the names of the rules that fired). Every decision reads the
    patch as it came, never a byte another rule has masked."""
    dead: Set[int] = set()
    fired: List[str] = []

    def rule(name: str, cond: bool, bytes_: tuple) -> None:
        if cond:
            dead.update(bytes_)
            fired.append(name)

    w1, w2 = _b(d, OSC1_WAVE), _b(d, OSC2_WAVE)
    own = w1 in OWN_OSC1
    ring = _b(d, RING) != 0
    dest_xmod = _b(d, MOD_DEST) == 2 and not (at_rest(d, OSC_LFO1, 64) and at_rest(d, PENV_DEPTH, 64))
    xmod_on = not own and (not at_rest(d, XMOD, 0) or dest_xmod)            # mv_voice.c 684, 757
    osc2_heard = not at_rest(d, BALANCE, 0) or ring or xmod_on              # g2 = 0 at BALANCE 0 (722..724, 758)
    osc1_heard = not at_rest(d, BALANCE, 127) or ring                       # g1 = 0 at BALANCE 127

    # always dead: panel-display bytes
    rule("lfo2-depth-select", True, (LFO2_DSEL,))                           # which depth the LFO2 knob edits
    rule("morph-indicators", True, IND_BYTES)
    rule("velocity-off", _b(d, VELO_SW) == 0, tuple(range(V_FIRST, V_LAST + 1)))
    # effects
    rule("delay-off", at_rest(d, DLY_LEVEL, 0), (DLY_TYPE, DLY_TIME, DLY_FBK))
    rule("mfx-off", at_rest(d, MFX_LEVEL, 0), (MFX_TYPE,))
    # oscillators
    rule("osc2-silent", not osc2_heard,
         (OSC2_WAVE, OSC2_SYNC, OSC2_RANGE, OSC2_FINE, OSC2_C1, OSC2_C2, OSC2_TABLE))
    # OSC1 silent: its wave is dead too, so the rule may not lean on the wave (a SUPER SAW turns SYNC off; with
    # the wave free, SYNC could come back): it needs the SYNC byte itself at 0. Found by test_wp2 part 2.
    osc1_dead = not osc1_heard and _b(d, OSC2_SYNC) == 0
    rule("osc1-silent", osc1_dead, (OSC1_WAVE, OSC1_C1, OSC1_C2, OSC1_TABLE, XMOD))
    rule("osc1-own-wave", own and not osc1_dead, (OSC2_SYNC, XMOD))         # SUPER SAW / FEEDBACK: no sync, X-MOD
    rule("osc1-table-unused", w1 != OSC1_WT, (OSC1_TABLE,))
    rule("osc2-table-unused", w2 != OSC2_WT, (OSC2_TABLE,))
    # LFO1: dead when nothing reads it
    lfo1_used = (not at_rest(d, OSC_LFO1, 64) or not at_rest(d, FLT_LFO1, 64) or not at_rest(d, AMP_LFO1, 64)
                 or _b(d, PAN_MODE) != 0
                 or (osc1_heard and w1 < len(OSC1_C2LFO) and OSC1_C2LFO[w1] and not at_rest(d, OSC1_C2, 0))
                 or (osc2_heard and w2 < len(OSC2_C2LFO) and OSC2_C2LFO[w2] and not at_rest(d, OSC2_C2, 0)))
    rule("lfo1-unused", not lfo1_used, (LFO1_WAVE, LFO1_RATE, LFO1_FADE))
    rule("lfo2-unused", at_rest(d, PITCH_LFO2, 64) and at_rest(d, FLT_LFO2, 64) and at_rest(d, AMP_LFO2, 64),
         (LFO2_RATE,))
    # envelopes
    rule("pitch-env-off", at_rest(d, PENV_DEPTH, 64), (PENV_A, PENV_D))
    rule("pitch-dest-unused", at_rest(d, OSC_LFO1, 64) and at_rest(d, PENV_DEPTH, 64), (MOD_DEST,))
    rule("filter-env-off", at_rest(d, FENV_DEPTH, 64), (FENV_A, FENV_D, FENV_S, FENV_R))
    # voice
    rule("portamento-off", _b(d, PORTA_SW) == 0, (PORTA_TIME,))
    rule("legato-unused", _b(d, MONO) == 0 and _b(d, UNISON) == 0, (LEGATO,))   # mv_voice.c 387..408
    rule("unison-off", _b(d, UNISON) == 0, (UNISON_DET,))
    # the CONTROL / VELOCITY offsets of a dead parameter are dead too
    for at in list(dead):
        if at in MORPH_OF:
            c, v = MORPH_OF[at]
            dead.update((c, c + 1, v, v + 1))
    return dead, fired


def mask(d: bytes) -> Tuple[bytes, List[str]]:
    """The patch's sound bytes (16..238, then the 3 JP-8080 extras) with every dead byte set to a fixed value:
    0, or 0 / 127 for a morph offset pair (its neutral)."""
    dead, fired = dead_bytes(d)
    morph_hi = {o for _, c, v in MORPH for o in (c, v)}
    out = bytearray()
    for i in list(range(NAME_END, SOUND_END)) + list(EXTRA):
        if i in dead:
            out.append(0 if i in morph_hi else (NEUTRAL if (i - 1) in morph_hi else 0))
        else:
            out.append(_b(d, i))
    return bytes(out), fired


def sha_dead(d: bytes) -> str:
    """D2 identity: same sound at rest."""
    return hashlib.sha1(mask(d)[0]).hexdigest()[:16]
