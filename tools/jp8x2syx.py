#!/usr/bin/env python3
"""jp8x2syx.py - convert Arturia JUP-8000 V presets (.jp8x) to JP-8080 SysEx.

JT80x0 tool, stage 1a (core synth). Proposal:
claude/jt80x0-jp8x-import-proposal-2026-12-10.md

Input:  a .jp8x bank (zip of presets) and/or single preset files.
Output: <stem>_patches.syx      JP-8080 user patches  (02 00 pp 00), as a JP
                                patch-bank dump; 64 per file
        <stem>_performances.syx JP-8080 performances (03 pp ..), built from
                                "<NAME> Upper" / "<NAME> Lower" preset pairs;
                                64 per file
Both open in the JT80x0 web library like any JP bank file.

Mapping (worked out from the AZS Eternal bank, which exists in both formats):
  - continuous knobs: JP = round(JUP * 128), clamped 0..127
  - switches/enums:   JP = round(JUP * (steps - 1))
  - special cases are marked P (provisional) in MAP below: the AZS bank
    cannot confirm them. A bank put through DanCrg's converter will.
Not converted in 1a, taken from a neutral template instead:
  - MULTI-FX / DELAY (0x3D-0x42; their levels are set to 0, so they are off)
  - the JP-8080 velocity/control block (0x4D-0xF7)
  - performance common data (DUAL, split 60, PANEL SELECT UPPER, tempo 120)
AMP LEVEL is scaled across the whole run so the loudest patch becomes 127,
keeping the bank's balance (--raw-level keeps the .jp8x values).
When a .jp8x and a JP original differ (the sound designer retouched it on
the JUP), the .jp8x value is what goes out.

Usage:
  python tools/jp8x2syx.py BANK.jp8x [-o OUTDIR] [--report]
  python tools/jp8x2syx.py BANK.jp8x --compare ORIG_patches.mid [ORIG_perf.mid]

Standard library only.
"""
import argparse
import os
import re
import sys
import zipfile

PATCH_LEN = 248          # JP-8080 patch: 242 + 6 bytes on the wire
CHUNK1 = 242

# --------------------------------------------------------------------------
# .jp8x preset parsing (Boost text archive)
# --------------------------------------------------------------------------

def _int_at(d, p):
    sp = d.index(b' ', p)
    return int(d[p:sp]), sp + 1


def parse_preset(data):
    """Return (params: dict name->str, header_strings: list[str])."""
    # The parameter block is "<N> 0 0 0 <len> <name> <value> ..." with N
    # pairs. Try every candidate start until one parses cleanly.
    for m in re.finditer(rb' (\d{2,5}) 0 0 0 (?=\d+ [A-Za-z_])', data):
        n = int(m.group(1))
        p = m.end()
        params = {}
        try:
            for _ in range(n):
                ln, p = _int_at(data, p)
                name = data[p:p + ln].decode('ascii')
                p += ln + 1
                sp = data.index(b' ', p)
                params[name] = data[p:sp].decode('ascii')
                p = sp + 1
        except (ValueError, UnicodeDecodeError):
            continue
        if len(params) == n and n > 100:
            head = data[:m.start()]
            strs = [s.decode('latin-1') for s in
                    re.findall(rb'(?:^| )\d+ ([ -~]{12,})(?= \d| $)', head)]
            return params, strs
    raise ValueError('no parameter block found')


def read_inputs(paths):
    """Yield (preset_name, bytes) for every preset in the given inputs."""
    for path in paths:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as z:
                for info in z.infolist():
                    if info.is_dir():
                        continue
                    raw = z.read(info)
                    if raw.startswith(b'22 serialization::archive'):
                        yield os.path.basename(info.filename), raw
        else:
            with open(path, 'rb') as f:
                raw = f.read()
            if raw.startswith(b'22 serialization::archive'):
                yield os.path.basename(path), raw
            else:
                print(f'skip (not a JUP preset): {path}', file=sys.stderr)

# --------------------------------------------------------------------------
# JUP -> JP-8080 patch mapping
# --------------------------------------------------------------------------

def _f(p, k, default=0.0):
    try:
        return float(p[k])
    except (KeyError, ValueError):
        return default


def _c(v, hi=127):
    return max(0, min(hi, int(round(v))))


def u(k):
    """continuous knob, JP = JUP * 128"""
    return lambda p: _c(_f(p, k) * 128)


def e(k, steps):
    """switch/enum, JP = JUP * (steps - 1)"""
    return lambda p: _c(_f(p, k) * (steps - 1), steps - 1)


# OSC1 CTRL1 / CTRL2 live in a different JUP param for each waveform.
# Order of OSC1 waves is the same on both (0 SUPER SAW .. 6 TRIANGLE).
OSC1_CTRL = {
    0: ('OscPair_1_Detune', 'OscPair_1_Mix'),                       # confirmed
    1: ('OscPair_1_Offset', 'OscPair_1_LFO1DepthTriangleMod'),      # P
    2: ('OscPair_1_CutoffFrequency', 'OscPair_1_Resonance'),        # P
    3: ('OscPair_1_FeedbackAmount', 'OscPair_1_Harmonics'),         # P
    4: ('OscPair_1_PW', 'OscPair_1_PWMDepth'),                      # P
    5: ('OscPair_1_ShapeSawtooth', 'OscPair_1_LFO1_DepthSawtooth'), # P
    6: ('OscPair_1_ShapeTriangle', 'OscPair_1_LFO1_DepthTriangle'), # P
}


def osc1_ctrl(which):
    def fn(p):
        wave = _c(_f(p, 'OscPair_1_Waveform') * 6, 6)
        k = OSC1_CTRL[wave][which]
        scale = 127 if k == 'OscPair_1_PW' else 128   # PW seen as n/127
        return _c(_f(p, k) * scale)
    return fn


def _pan_on(p):
    return abs(_f(p, 'Amp_LFO1_DepthPan', 0.5) - 0.5) > 1e-6


def _play(p):
    """PlayMode -> (mono, legato). P: 0 Mono, 0.25 Legato, else Poly."""
    pm = _f(p, 'PlayMode', 0.5)
    if abs(pm) < 1e-6:
        return 1, 0
    if abs(pm - 0.25) < 1e-6:
        return 1, 1
    return 0, 0


# offset: (function, label, provisional?)
MAP = {
    0x10: (e('LFO1_Waveform', 4), 'LFO1 WAVE', False),
    0x11: (u('LFO1_RateUnSynced'), 'LFO1 RATE', False),
    0x12: (u('Fade_Fade'), 'LFO1 FADE', False),
    0x13: (u('LFO2_Rate'), 'LFO2 RATE', False),
    0x15: (e('OscPair_Common_RingModulatorOn', 2), 'RING', False),
    0x16: (u('OscPair_Common_CrossModulationDepth'), 'X-MOD DEPTH', False),
    0x17: (u('OscillatorBalance'), 'OSC BALANCE', False),
    0x18: (e('OscPair_Common_LFO1_EnvelopeDestination', 3), 'LFO1/ENV DEST', False),
    0x19: (u('OscPair_Common_LFO1_Depth'), 'OSC LFO1 DEPTH', False),
    0x1A: (u('OscPair_1_LFO2_Depth'), 'OSC LFO2 DEPTH', True),
    0x1B: (u('OscPair_Common_EnvelopeDepth'), 'PITCH ENV DEPTH', False),
    0x1C: (u('OscPair_Common_Attack'), 'PITCH ENV A', False),
    0x1D: (u('OscPair_Common_Decay'), 'PITCH ENV D', False),
    0x1E: (e('OscPair_1_Waveform', 7), 'OSC1 WAVE', False),
    0x1F: (osc1_ctrl(0), 'OSC1 CTRL1', True),
    0x20: (osc1_ctrl(1), 'OSC1 CTRL2', True),
    0x21: (e('OscPair_2_Waveform', 3), 'OSC2 WAVE', False),
    0x22: (e('OscPair_2_SyncOn', 2), 'OSC2 SYNC', False),
    # 25 = no shift, 1/96 per semitone; Macro 1/2 range mods are not read
    0x23: (lambda p: _c(25 + 96 * (_f(p, 'OscPair_2_Range', 0.5) - 0.5), 50),
           'OSC2 RANGE', True),
    0x24: (lambda p: _c(_f(p, 'OscPair_2_Fine', 0.5) * 100), 'OSC2 FINE', False),
    0x25: (u('OscPair_2_PulseWidth'), 'OSC2 CTRL1', True),
    0x26: (u('OscPair_2_PWMDepth'), 'OSC2 CTRL2', True),
    0x27: (e('Filter_TypeSelector', 3), 'FILTER TYPE', False),
    0x28: (e('Filter_Slope', 2), 'FILTER SLOPE', False),
    0x29: (u('Filter_CutoffFrequency'), 'CUTOFF', False),
    0x2A: (u('Filter_Resonance'), 'RESONANCE', False),
    0x2B: (u('Filter_KeyFollow'), 'KEY FOLLOW', False),
    0x2C: (u('Filter_LFO1_Depth'), 'FILTER LFO1 DEPTH', False),
    0x2D: (u('Filter_LFO2_Depth'), 'FILTER LFO2 DEPTH', False),
    # env depth is stored with a +0.028 offset (19 -> 0.1764, 100 -> 0.8093)
    0x2E: (lambda p: _c((_f(p, 'Filter_EnvelopeDepth', 0.528) - 0.028) * 128),
           'FILTER ENV DEPTH', False),
    0x2F: (u('FilterEnv_Attack'), 'FILTER A', False),
    0x30: (u('FilterEnv_Decay'), 'FILTER D', False),
    0x31: (u('FilterEnv_Sustain'), 'FILTER S', False),
    0x32: (u('FilterEnv_Release'), 'FILTER R', False),
    0x33: (u('Amp_Level'), 'AMP LEVEL', False),
    0x34: (lambda p: _c(_f(p, 'Amp_LFO1_DepthPan' if _pan_on(p)
                           else 'Amp_LFO1_Depth', 0.5) * 128),
           'AMP LFO1 DEPTH', False),
    0x35: (u('Amp_LFO2_Depth'), 'AMP LFO2 DEPTH', False),
    0x36: (u('AmpEnv_Attack'), 'AMP A', False),
    0x37: (u('AmpEnv_Decay'), 'AMP D', False),
    0x38: (u('AmpEnv_Sustain'), 'AMP S', False),
    0x39: (u('AmpEnv_Release'), 'AMP R', False),
    0x3A: (lambda p: 1 if _pan_on(p) else 0, 'PAN MODE', False),
    0x3B: (u('ToneControl_Bass'), 'TONE BASS', False),
    0x3C: (u('ToneControl_Treble'), 'TONE TREBLE', False),
    0x43: (lambda p: _c(_f(p, 'BendRange', 2 / 11) * 11, 12), 'BEND UP', True),
    0x44: (lambda p: _c(_f(p, 'BendRange', 2 / 11) * 11, 12), 'BEND DOWN', True),
    0x45: (lambda p: 1 if _f(p, 'Glider_Time') > 0 else 0, 'PORTA SW', True),
    0x46: (lambda p: _c(_f(p, 'Glider_Time') * 128) if _f(p, 'Glider_Time') > 0
           else TEMPLATE_PATCH[0x46], 'PORTA TIME', False),
    0x47: (lambda p: _play(p)[0], 'MONO', True),
    0x48: (lambda p: _play(p)[1], 'LEGATO', True),
    0x49: (e('OscPair_1_Octave', 5), 'OSC SHIFT', False),
    0x4C: (lambda p: 1 if _f(p, 'Amp_Vel') > 0 else 0, 'VELOCITY SW', True),
}

FX_LEVEL_OFFSETS = (0x3E, 0x42)     # MULTI-FX level, DELAY level -> 0

# Neutral template for the bytes 1a does not convert: the most common value
# of each byte across the AZS Eternal JP-8000 patch bank (FX levels set to 0
# by to_patch). Bytes in MAP are overwritten.
TEMPLATE_PATCH = bytes.fromhex(
    '494e4954205041544348202020202020'      # 0x00
    '0040004c0000000000404f400000007f'      # 0x10
    '0000001932000002007f004040403f00'      # 0x20
    '0000007f404001007f18004040000000'      # 0x30
    '40400002020040000002007f007f007f'      # 0x40
    '007f007f007f007f007f007f007f007f'      # 0x50
    '007f007f007f007f007f007f007f007f'      # 0x60
    '007f007f007f007f007f007f007f007f'      # 0x70
    '007f007f007f007f007f007f007f007f'      # 0x80
    '007f007f007f007f00007f00007f007f'      # 0x90
    '007f007f007f007f007f007f007f007f'      # 0xA0
    '007f007f007f007f007f007f007f007f'      # 0xB0
    '007f007f007f007f007f007f007f007f'      # 0xC0
    '007f007f007f007f007f007f007f007f'      # 0xD0
    '007f007f007f007f007f007f01000100'      # 0xE0
    '0000000005000000'      # 0xF0
)
assert len(TEMPLATE_PATCH) == PATCH_LEN


AMP_LEVEL = 0x33


def level_gain(patches):
    """Gain that brings the bank's loudest AMP LEVEL to 127 (decision D1c:
    sound designers often trim levels on the JUP; the bank's balance is kept,
    its overall level restored)."""
    top = max((pt[AMP_LEVEL] for pt in patches), default=0)
    return 127.0 / top if top else 1.0


def scale_level(patch, gain):
    d = bytearray(patch)
    d[AMP_LEVEL] = _c(d[AMP_LEVEL] * gain)
    return bytes(d)


def jp_name(s):
    s = ''.join(ch if 32 <= ord(ch) <= 125 else ' ' for ch in s.upper())
    return s[:16].ljust(16).encode('ascii')


def to_patch(params, name):
    d = bytearray(TEMPLATE_PATCH)
    d[0:16] = jp_name(name)
    for off in FX_LEVEL_OFFSETS:
        d[off] = 0
    for off, (fn, _, _) in MAP.items():
        d[off] = fn(params)
    return bytes(d)

# --------------------------------------------------------------------------
# JP-8080 SysEx writing
# --------------------------------------------------------------------------

def dt1(addr, data):
    body = bytes(addr) + data
    ck = (128 - sum(body) % 128) % 128
    return b'\xf0\x41\x10\x00\x06\x12' + body + bytes([ck, 0xf7])


def addr_add(base, n):
    """Add n to a 4-byte 7-bit Roland address."""
    v = 0
    for b in base:
        v = (v << 7) | b
    v += n
    return [(v >> 21) & 0x7f, (v >> 14) & 0x7f, (v >> 7) & 0x7f, v & 0x7f]


def user_patch_msgs(slot, patch):
    # As a JP patch-bank dump: 02 00 (2*slot) 00, then 02 00 (2*slot+1) 00
    return (dt1([0x02, 0x00, 2 * slot, 0x00], patch[:CHUNK1]) +
            dt1([0x02, 0x00, 2 * slot + 1, 0x00], patch[CHUNK1:]))


# Performance common (03 pp 00 00, 08 00, 10 00, 11 00): the most common
# values of the AZS Eternal performances (KEY MODE DUAL, SPLIT 60, tempo 120),
# except PANEL SELECT (0x12) = 0 UPPER, as JT80x0's own export writes it.
PERF_C0 = bytes.fromhex('013c003200000200000400000300000e0100007800')  # 0x10..0x24
PERF_08 = bytes.fromhex('00000000000101000a6004003c3c50647f7f7f7f7f7f786e20'
                        '4000407f60000a324000004040000000')
PERF_PART_U = bytes.fromhex('0000001806000000')   # 03 pp 10 00
PERF_PART_L = bytes.fromhex('0000001800000000')   # 03 pp 11 00


def perf_msgs(slot, name, upper, lower):
    c0 = jp_name(name) + PERF_C0
    out = dt1([0x03, slot, 0x00, 0x00], c0)
    out += dt1([0x03, slot, 0x08, 0x00], PERF_08)
    out += dt1([0x03, slot, 0x10, 0x00], PERF_PART_U)
    out += dt1([0x03, slot, 0x11, 0x00], PERF_PART_L)
    for base, patch in (([0x03, slot, 0x40, 0x00], upper),
                        ([0x03, slot, 0x42, 0x00], lower)):
        out += dt1(base, patch[:CHUNK1])
        out += dt1(addr_add(base, CHUNK1), patch[CHUNK1:])
    return out

# --------------------------------------------------------------------------
# Reading JP files (for --compare)
# --------------------------------------------------------------------------

def read_sysex(path):
    d = open(path, 'rb').read()
    out, i = [], 0
    if d.startswith(b'MThd'):           # SMF: F0 <varlen> <data...F7>
        while True:
            i = d.find(b'\xf0', i)
            if i < 0:
                break
            p, ln = i + 1, 0
            while True:
                b = d[p]
                p += 1
                ln = (ln << 7) | (b & 0x7f)
                if not b & 0x80:
                    break
            body = d[p:p + ln]
            if body[:1] == b'\x41' and body[-1:] == b'\xf7':
                out.append(b'\xf0' + body)
                i = p + ln
            else:
                i += 1
    else:
        while True:
            i = d.find(b'\xf0\x41', i)
            if i < 0:
                break
            j = d.index(b'\xf7', i)
            out.append(d[i:j + 1])
            i = j + 1
    return out


def jp_memory(path):
    """Address -> bytes image of all DT1s in a JP file."""
    mem = {}
    for m in read_sysex(path):
        if m[5] != 0x12:
            continue
        a = m[6:10]
        for k, b in enumerate(m[10:-2]):
            mem[tuple(addr_add(a, k))] = b
    return mem


def jp_patches(path):
    """Return {name: patch} for user patches and {name: (up, lo)} for perfs."""
    msgs = [m for m in read_sysex(path) if m[5] == 0x12]
    pats, perfs = {}, {}
    i = 0
    while i < len(msgs):
        a = msgs[i][6:10]
        if a[0] == 0x02 and i + 1 < len(msgs):
            p = msgs[i][10:-2] + msgs[i + 1][10:-2]
            pats[p[:16].decode('latin-1').rstrip()] = p
            i += 2
            continue
        if a[0] == 0x03 and a[2] == 0x00 and i + 7 < len(msgs):
            name = msgs[i][10:26].decode('latin-1').rstrip()
            up = msgs[i + 4][10:-2] + msgs[i + 5][10:-2]
            lo = msgs[i + 6][10:-2] + msgs[i + 7][10:-2]
            perfs[name] = (up, lo)
            i += 8
            continue
        i += 1
    return pats, perfs


def _key(s):
    """Name key for pairing: upper case, letters and digits only."""
    return re.sub(r'[^A-Z0-9]', '', s.upper())


def _find(name, names):
    """Pair a JUP name with a JP name: exact key, then key without a trailing
    'AZ' tag, then without the 2-letter category prefix (LD/PL/SY...)."""
    k = _key(name)
    for n in names:
        if _key(n) in (k, k + 'AZ'):
            return n
    k2 = _key(name[3:]) if len(name) > 3 and name[2] == ' ' else k
    for n in names:
        n2 = n[3:] if len(n) > 3 and n[2] == ' ' else n
        kn = _key(n2)
        if kn.endswith('AZ'):
            kn = kn[:-2]
        if kn == k2:
            return n
    return None


def compare(converted_pats, converted_perfs, orig_paths):
    jp_p, jp_pf = {}, {}
    for path in orig_paths:
        a, b = jp_patches(path)
        jp_p.update(a)
        jp_pf.update(b)
    pairs = []      # (label, converted, original)
    swapped = []
    for name, patch in converted_pats:
        hit = _find(name, jp_p)
        if hit:
            pairs.append((name, patch, jp_p[hit]))
    for name, up, lo in converted_perfs:
        hit = _find(name, jp_pf)
        if not hit:
            continue
        o_up, o_lo = jp_pf[hit]
        # The sound designer's Upper/Lower names do not always follow the JP
        # parts: compare in whichever orientation fits better.
        keep = sum(up[o] == o_up[o] for o in MAP) + sum(lo[o] == o_lo[o] for o in MAP)
        flip = sum(up[o] == o_lo[o] for o in MAP) + sum(lo[o] == o_up[o] for o in MAP)
        if flip > keep:
            o_up, o_lo = o_lo, o_up
            swapped.append(name)
        pairs.append((name + ' Upper', up, o_up))
        pairs.append((name + ' Lower', lo, o_lo))
    print(f'compare: {len(pairs)} patches paired by name '
          f'({len(converted_pats)} singles, {len(converted_perfs)} performances '
          f'converted)')
    if swapped:
        print(f'  {len(swapped)} performances have Upper/Lower the other way '
              f'round from the JP original (compared swapped)')
    if not pairs:
        return
    tot = ok = 0
    print(f'{"byte":5} {"parameter":18} {"P":1} {"exact":>7} {"±2":>7}  '
          'worst cases (JP orig -> converted)')
    for off in sorted(MAP):
        _, label, prov = MAP[off]
        ex = near = 0
        bad = []
        for name, c, o in pairs:
            if c[off] == o[off]:
                ex += 1
            else:
                bad.append((abs(c[off] - o[off]), name, o[off], c[off]))
            if abs(c[off] - o[off]) <= 2:
                near += 1
        tot += len(pairs)
        ok += ex
        bad.sort(reverse=True)
        worst = ', '.join(f'{n} {a}->{b}' for _, n, a, b in bad[:3])
        print(f'0x{off:02X}  {label:18} {"P" if prov else " "} '
              f'{ex:3}/{len(pairs):<3} {near:3}/{len(pairs):<3}  {worst}')
    print(f'total: {ok}/{tot} exact ({100.0 * ok / tot:.1f} %)')

# --------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('inputs', nargs='+', help='.jp8x bank(s) or preset file(s)')
    ap.add_argument('-o', '--outdir', default='.', help='output folder')
    ap.add_argument('--stem', help='output file stem (default: first input)')
    ap.add_argument('--raw-level', action='store_true',
                    help='keep AMP LEVEL exactly as the .jp8x has it '
                         '(default: scale so the loudest patch is 127)')
    ap.add_argument('--report', action='store_true',
                    help='list each preset and its JUP comment')
    ap.add_argument('--compare', nargs='+', metavar='JP_FILE',
                    help='JP .mid/.syx originals to diff against (T1/T3)')
    a = ap.parse_args(argv)

    singles, halves = [], {}
    for fname, raw in read_inputs(a.inputs):
        try:
            params, strs = parse_preset(raw)
        except ValueError as ex:
            print(f'skip {fname}: {ex}', file=sys.stderr)
            continue
        m = re.match(r'(.*) (Upper|Lower)$', fname)
        if m:
            # names can carry a stray trailing space ("PD SUPERPAD  Upper")
            halves.setdefault(m.group(1).strip(), {})[m.group(2)] = (params, strs)
        else:
            singles.append((fname, params, strs))
        if a.report:
            note = max(strs, key=len) if strs else ''
            print(f'{fname:32} {note[:100]}')

    perfs = []
    for name in sorted(halves):
        h = halves[name]
        if 'Upper' in h and 'Lower' in h:
            perfs.append((name, h['Upper'][0], h['Lower'][0]))
        else:   # an unpaired half is just a single
            part = 'Upper' if 'Upper' in h else 'Lower'
            singles.append((f'{name} {part}', h[part][0], h[part][1]))

    conv_pats = [(n, to_patch(p, n)) for n, p, _ in singles]
    conv_perfs = [(n, to_patch(u_, n), to_patch(l_, n)) for n, u_, l_ in perfs]
    if not a.raw_level:
        gain = level_gain([pt for _, pt in conv_pats] +
                          [pt for _, up, lo in conv_perfs for pt in (up, lo)])
        conv_pats = [(n, scale_level(pt, gain)) for n, pt in conv_pats]
        conv_perfs = [(n, scale_level(up, gain), scale_level(lo, gain))
                      for n, up, lo in conv_perfs]
        print(f'amp level: x{gain:.3f} (loudest patch in the bank -> 127)')

    stem = a.stem or os.path.splitext(os.path.basename(a.inputs[0]))[0]
    os.makedirs(a.outdir, exist_ok=True)
    written = []
    for i in range(0, len(conv_pats), 64):
        part = conv_pats[i:i + 64]
        suffix = '' if len(conv_pats) <= 64 else f'_{i // 64 + 1}'
        path = os.path.join(a.outdir, f'{stem}_patches{suffix}.syx')
        with open(path, 'wb') as f:
            for slot, (_, patch) in enumerate(part):
                f.write(user_patch_msgs(slot, patch))
        written.append((path, len(part)))
    for i in range(0, len(conv_perfs), 64):
        part = conv_perfs[i:i + 64]
        suffix = '' if len(conv_perfs) <= 64 else f'_{i // 64 + 1}'
        path = os.path.join(a.outdir, f'{stem}_performances{suffix}.syx')
        with open(path, 'wb') as f:
            for slot, (n, up, lo) in enumerate(part):
                f.write(perf_msgs(slot, n, up, lo))
        written.append((path, len(part)))
    for path, n in written:
        print(f'wrote {path} ({n})')
    if a.compare:
        compare(conv_pats, conv_perfs, a.compare)
    return 0


if __name__ == '__main__':
    sys.exit(main())
