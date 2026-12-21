#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""JT-80x0 PATTERN presets (Kris, 13 Dec 2026): tools/patterns/patterns.txt -> the firmware's PATTERN clips
(firmware/gen/mv_pclips.h, P1, P2 .. on the FM-1: public, tracked) and one standard MIDI file a pattern
(tools/patterns/mid/, for a DAW).

    python3 tools/patterns/gen_pattern_mids.py                 # both (run it after editing patterns.txt)
    python3 tools/patterns/gen_pattern_mids.py --check         # parse and report only, nothing written
    python3 tools/patterns/gen_pattern_mids.py --gate-cc 7 --hold --out DIR   # .mid gates on CC 7 (AMP LEVEL) with a
                                                               # held C3: what the editor page can import

Clips: coded as tools/mid2clip.py codes the factory clips (its code(): mv_seq.h FLASH), played from flash.
  BASS  the notes on ROOT C4 (60), velocity 100 (127 accented): TRANSPOSE moves them from the key
  GATE  points on SEQ GATE (CC 85, mv_seq.h MV_SEQ_GATE_CC) at every level change, on the 4-tick grid; no notes, no
        ROOT (a gate never transposes, and the part's keys play as they would)
MIDI files: format 0, 96 ticks a quarter, 120 BPM, the track named after the pattern; the gates are CC 85 points
only (--hold adds a C3 across the bar: the editor page and mid2clip keep only parts with notes).
Standard library only. Both outputs are made from patterns.txt: regenerate, never edit them."""
import argparse
import os
import re
import struct
import sys

PPQN = 96
STEP16 = PPQN // 4                              # a 16th: 24 ticks
BAR = 4 * PPQN
ROOT = 60                                       # C4 (Kris 21 Dec: was C2, too low under the bass
                                                # presets' OSC SHIFT; C4 is where the keys play them)
GATE_NOTE = 60                                  # C3: the held note of a gate file
VEL, VEL_ACC = 100, 127
PT_GRID = 4                                     # MV_SEQ_PT_GRID
GATE_CC = 85                                    # SEQ GATE (mv_seq.h MV_SEQ_GATE_CC)
PT = 0x80                                       # a point's velocity flag (mv_seq.h MV_SEQ_PT)
STEPS = {'1/32': PPQN // 8, '1/16': PPQN // 4, '1/16T': PPQN // 6}
SLIDE_OVER = 2                                  # a slide's overlap into the next note (ticks)


class SpecError(ValueError):
    pass


def parse(path):
    """[(kind, name, short, arg, tokens, line number)] from the spec"""
    out = []
    with open(path, encoding='utf-8') as f:
        lines = f.readlines()
    for no, raw in enumerate(lines, 1):
        s = raw.split('#', 1)[0].strip()
        if not s:
            continue
        m = re.match(r'(BASS|GATE)\s+(.*)$', s)
        if not m:
            raise SpecError(f'line {no}: neither BASS nor GATE')
        f = [x.strip() for x in m.group(2).split('|', 3)]
        if len(f) != 4:
            raise SpecError(f'line {no}: name | short | gate-or-step | steps')
        name, short, arg, body = f
        if not 0 < len(name) <= 16 or not 0 < len(short) <= 6 or not re.fullmatch(r'[ -~]+', name + short):
            raise SpecError(f'line {no}: name 1..16, short 1..6 printable characters')
        out.append((m.group(1), name, short, arg, body.replace('|', ' ').split(), no))
    return out


def bass_notes(tokens, gate, no):
    """(on, off, note, velocity) from a BASS line's steps"""
    if len(tokens) not in (16, 32):
        raise SpecError(f'line {no}: {len(tokens)} steps (16 or 32)')
    if not 0.05 <= gate <= 1.0:
        raise SpecError(f'line {no}: gate {gate} (0.05 .. 1.0)')
    starts = []                                 # [step, note, accent, slide, span]
    for i, t in enumerate(tokens):
        if t == '.':
            continue
        if t == '_':
            if not starts or starts[-1][0] + starts[-1][4] != i:
                raise SpecError(f'line {no}: step {i + 1}: "_" after no note')
            starts[-1][4] += 1
            continue
        m = re.fullmatch(r'(-?\d+)([!~]*)', t)
        if not m or not -12 <= int(m.group(1)) <= 24:
            raise SpecError(f'line {no}: step {i + 1}: "{t}"')
        starts.append([i, ROOT + int(m.group(1)), '!' in m.group(2), '~' in m.group(2), 1])
    if not starts:
        raise SpecError(f'line {no}: no notes')
    loop, out = len(tokens) * STEP16, []
    for k, (i, n, acc, sl, span) in enumerate(starts):
        on = i * STEP16
        if sl:
            nxt = starts[(k + 1) % len(starts)][0] * STEP16 + (loop if k + 1 == len(starts) else 0)
            off = min(nxt + SLIDE_OVER, on + loop - 1)
        else:
            off = on + max(1, round(gate * span * STEP16))
        out.append((on, off, n, VEL_ACC if acc else VEL))
    return out, loop


SHAPES = {'/': 1, ')': 2, '(': 3}               # a level's ramp to the next point: LIN, EXP, LOG (mv_ramp.h SHAPE)


def gate_levels(tokens, step, no):
    """([(tick, level)], loop): a point at each change (the first at 0); a shaped level's tick carries its shape
    (its offset in the 4-tick grid step, as the editor writes it: Kris 21 Dec), and the next level is always a point
    (where its ramp lands). '-': no point (a level held, or a ramp still on its way). 1 bar, or 2 when there are a
    bar's worth of levels twice over"""
    if step not in STEPS:
        raise SpecError(f'line {no}: step {step} (one of {", ".join(STEPS)})')
    st, lv = STEPS[step], []
    for t in tokens:
        sh = SHAPES.get(t[-1:], 0) if len(t) > 1 else 0
        b = t[:-1] if sh else t
        if b == '-' and not sh:
            lv.append(None)
        elif b == 'X':
            lv.append((127, sh))
        elif b == '.':
            lv.append((0, sh))
        elif b.isdigit() and int(b) <= 127:
            lv.append((int(b), sh))
        else:
            raise SpecError(f'line {no}: level "{t}"')
    n = BAR // st
    if len(lv) == 2 * n:
        n *= 2                                  # (two bars, as written)
    elif n % len(lv):
        raise SpecError(f'line {no}: {len(lv)} levels fill neither a bar of {n} nor two')
    if lv[0] is None:
        raise SpecError(f'line {no}: the first level is "-"')
    out, last = [], None
    for i in range(n):
        x = lv[i % len(lv)]
        if x is None:
            continue
        v, sh = x
        if last is None or v != last[0] or sh or last[1]:
            t = i * st
            if t % PT_GRID:
                raise SpecError(f'line {no}: tick {t} is off the {PT_GRID}-tick point grid')
            out.append((t + sh, v))
            last = (v, sh)
    if len(set(v for _t, v in out)) < 2:
        raise SpecError(f'line {no}: the level never changes')
    return out, n * st


def ramp_value(v0, v1, f, sh):
    """mv_ramp_value in floats: the way along f (0..1) from v0 to v1"""
    g = {1: f, 2: f * f, 3: 1 - (1 - f) * (1 - f)}.get(sh, 0.0)
    return round(v0 + (v1 - v0) * g)


def gate_steps(levels, loop):
    """the levels as a DAW plays them: each ramp written out as a CC every 4 ticks (the .mid files)"""
    out = []
    for k, (t, v) in enumerate(levels):
        sh = t % PT_GRID
        out.append((t, v))
        if sh:
            t1, v1 = levels[(k + 1) % len(levels)]
            g0, g1 = t - sh, t1 - t1 % PT_GRID + (loop if k + 1 == len(levels) else 0)
            for x in range(g0 + PT_GRID, g1, PT_GRID):
                out.append((x % loop, ramp_value(v, v1, (x - g0) / (g1 - g0), sh)))
    return sorted(out)


def vlq(n):
    b = [n & 0x7F]
    n >>= 7
    while n:
        b.append(0x80 | (n & 0x7F))
        n >>= 7
    return bytes(reversed(b))


def smf(name, events, loop):
    """format 0 MIDI file. events: (tick, order, bytes); an end-of-track at the loop's end"""
    body = vlq(0) + b'\xFF\x03' + vlq(len(name)) + name.encode('ascii')
    body += vlq(0) + b'\xFF\x51\x03' + (500000).to_bytes(3, 'big')       # 120 BPM
    body += vlq(0) + b'\xFF\x58\x04\x04\x02\x18\x08'                     # 4/4
    now = 0
    for t, _o, ev in sorted(events, key=lambda e: (e[0], e[1])):
        body += vlq(t - now) + ev
        now = t
    body += vlq(loop - now) + b'\xFF\x2F\x00'
    return b'MThd' + struct.pack('>IHHH', 6, 0, 1, PPQN) + b'MTrk' + struct.pack('>I', len(body)) + body


def bass_file(name, notes, loop):
    ev = []
    for on, off, n, v in notes:
        off = min(off, loop)                     # (a slide off the last note: ends with the loop)
        ev.append((on, 1, bytes((0x90, n, v))))
        ev.append((off, 0, bytes((0x80, n, 0))))  # (at one tick, offs before ons)
    return smf(name, ev, loop)


def gate_file(name, levels, cc, hold, loop=BAR):
    ev = [(t, 2, bytes((0xB0, cc, v))) for t, v in gate_steps(levels, loop)]
    if hold:
        ev.append((0, 1, bytes((0x90, GATE_NOTE, VEL))))
        ev.append((loop - 1, 0, bytes((0x80, GATE_NOTE, 0))))
    return smf(name, ev, loop)


def clip_events(notes=(), levels=(), loop=BAR):
    """a clip's events [(tick, note or CC, velocity)] as the firmware plays them: note-offs, then points, then
    note-ons at a tick (mid2clip.clip_of's order); a note-off at the loop's last tick at the latest"""
    ev = []
    for on, off, n, v in notes:
        ev.append((on, 2, n, v))
        ev.append((max(on + 1, min(off, loop - 1)) if on + 1 < loop else on, 0, n, 0))
    for t, v in levels:
        ev.append((t, 1, GATE_CC, PT | v))
    ev.sort(key=lambda e: (e[0], e[1]))
    return [(t, n, v) for t, _k, n, v in ev]


def clean_name(name):
    """as the FM-1 shows a name (mid2clip.clean_name): upper case, characters 32..95, no quote or backslash"""
    return ''.join(c if 32 <= ord(c) <= 95 and c not in '"\\' else ' ' for c in name.upper())


def header(clips, path, src):
    """firmware/gen/mv_pclips.h: clips [(name, bars, root, events)], coded by mid2clip's code()"""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
    from mid2clip import code                   # (one coder for the factory and the PATTERN clips)
    lines = ['/* SPDX-License-Identifier: GPL-3.0-only */',
             '/* JT-80x0 PATTERN clips (Kris 13 Dec 2026): made by tools/patterns/gen_pattern_mids.py from',
             f' * tools/patterns/{os.path.basename(src)}: do not edit. Public (our own patterns): shown after the 12 user clips',
             ' * as P1, P2 .., before any local factory clips (F1 ..). Each clip: its name, LENGTH in bars, ROOT (0xFF: none,',
             ' * a gate), events, their coded bytes (mv_seq.h FLASH: played straight from here). */',
             '#pragma once', '#include <stdint.h>', '']
    total, rows = 0, []
    for i, (name, bars, root, events) in enumerate(clips):
        b = list(code(events))
        total += len(b)
        lines.append(f'static const uint8_t MV_PCLIP_EV{i}[{len(b)}] = {{   /* P{i + 1} {name} */')
        lines += ['    ' + ', '.join(str(x) for x in b[j:j + 24]) + ',' for j in range(0, len(b), 24)]
        lines.append('};')
        rows.append(f'    {{"{clean_name(name)}", {bars}, {root}, {len(events)}, {len(b)}, MV_PCLIP_EV{i}}},')
    lines += ['', f'#define MV_PCLIP_N {len(clips)}u', 'static const mv_fclip_t MV_PCLIPS[MV_PCLIP_N] = {'] + rows
    lines += ['};', f'/* {len(clips)} clips, {total} bytes of events */']
    with open(path, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    return total


def fname(kind, k, short):
    return f'{"B" if kind == "BASS" else "G"}{k:02d}_{short}.mid'


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--spec', default=os.path.join(here, 'patterns.txt'))
    ap.add_argument('--out', default=os.path.join(here, 'mid'))
    ap.add_argument('--gate-cc', type=int, default=85, choices=(7, 85))
    ap.add_argument('--hold', action='store_true', help='gate .mid files: a held C3 across the bar')
    ap.add_argument('--header', default=os.path.join(here, '..', '..', 'firmware', 'gen', 'mv_pclips.h'))
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args(argv)
    try:
        spec = parse(a.spec)
        files, clips, nb, ng = [], [], 0, 0
        for kind, name, short, arg, tokens, no in spec:
            if kind == 'BASS':
                nb += 1
                notes, loop = bass_notes(tokens, float(arg), no)
                files.append((fname(kind, nb, short), bass_file(name, notes, loop),
                              f'P{len(clips) + 1:<3} {len(notes)} notes, {loop // BAR} bar{"s" if loop > BAR else ""}'))
                clips.append((name, loop // BAR, ROOT, clip_events(notes=notes, loop=loop)))
            else:
                ng += 1
                lv, gloop = gate_levels(tokens, arg, no)
                files.append((fname(kind, ng, short), gate_file(name, lv, a.gate_cc, a.hold, gloop),
                              f'P{len(clips) + 1:<3} {len(lv)} points on CC {a.gate_cc}, step {arg}, '
                              f'{gloop // BAR} bar{"s" if gloop > BAR else ""}'))
                clips.append((name, gloop // BAR, 0xFF, clip_events(levels=lv, loop=gloop)))
    except (SpecError, ValueError) as e:
        print(f'{a.spec}: {e}', file=sys.stderr)
        return 1
    if len({short for _k, _n, short, *_ in spec}) != len(spec):
        print(f'{a.spec}: two patterns share a short name', file=sys.stderr)
        return 1
    if not a.check:
        os.makedirs(a.out, exist_ok=True)
    for fn, data, what in files:
        if not a.check:
            with open(os.path.join(a.out, fn), 'wb') as f:
                f.write(data)
        print(f'{fn:22s} {what}')
    print(f'{nb} bass, {ng} gates{"" if a.check else " -> " + a.out}')
    if not a.check and a.gate_cc == GATE_CC and not a.hold:   # (the firmware's clips: only from the defaults)
        n = header(clips, a.header, a.spec)
        print(f'{os.path.normpath(a.header)}: {len(clips)} clips, {n} bytes of events')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
