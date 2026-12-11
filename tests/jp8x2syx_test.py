#!/usr/bin/env python3
"""Unit test for tools/jp8x2syx.py on a synthetic JUP-8000 V bank (no third-
party presets). Run from the repo root: python tests/jp8x2syx_test.py"""
import io
import os
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
import jp8x2syx as j  # noqa: E402

FAILS = []


def check(cond, what):
    print(('pass ' if cond else 'FAIL ') + what)
    if not cond:
        FAILS.append(what)


def preset(name, params):
    """Build a minimal preset in the plugin's Boost text-archive shape."""
    head = (f'22 serialization::archive 10 0 7 0 7 {len(name)} {name} 9 TEST BANK '
            f'0  0 0 0 0 0 0 30 Synthetic preset for unit test 0 0 0 7 0 0 0 0 0 0 ')
    # pad to >100 params so the block is recognised
    allp = dict(params)
    for i in range(120):
        allp.setdefault(f'Zz_Pad{i:03d}', '0')
    body = f'{len(allp)} 0 0 0 ' + ''.join(
        f'{len(k)} {k} {v} ' for k, v in sorted(allp.items()))
    return (head + body + '0 0 ').encode('ascii')


BASE = {
    'LFO1_Waveform': '0.33333334',          # 1
    'LFO1_RateUnSynced': '0.5',             # 64
    'OscPair_1_Waveform': '0',              # SUPER SAW
    'OscPair_1_Detune': '0.703125',         # 90
    'OscPair_1_Mix': '0.9921875',           # 127
    'OscPair_2_Range': '0.625',             # +12 -> 37
    'OscPair_2_Fine': '0.5',                # 50
    'Filter_TypeSelector': '0.5',           # 1 (BPF)
    'Filter_CutoffFrequency': '0.78125',    # 100
    'Filter_Resonance': '0.25',             # 32
    'Filter_EnvelopeDepth': '0.8093',       # 100
    'Amp_LFO1_DepthPan': '0.625',           # pan on, 80
    'Amp_LFO1_Depth': '0.5',
    'AmpEnv_Sustain': '1',                  # clamps to 127
    'OscPair_1_Octave': '0.75',             # 3
    'PlayMode': '0.5',                      # poly
    'Glider_Time': '0.1953125',             # porta on, 25
    'Amp_Vel': '0.348',                     # velocity on
}


def main():
    pre = preset('LD TEST', BASE)
    params, strs = j.parse_preset(pre)
    check(params['Filter_CutoffFrequency'] == '0.78125', 'parse: parameter block')
    check(any('Synthetic' in s for s in strs), 'parse: header comment')

    d = j.to_patch(params, 'LD TEST')
    expect = {0x10: 1, 0x11: 64, 0x1E: 0, 0x1F: 90, 0x20: 127, 0x23: 37,
              0x24: 50, 0x27: 1, 0x29: 100, 0x2A: 32, 0x2E: 100, 0x34: 80,
              0x3A: 1, 0x38: 127, 0x49: 3, 0x47: 0, 0x48: 0, 0x45: 1,
              0x46: 25, 0x4C: 1, 0x3E: 0, 0x42: 0}
    bad = {hex(o): (d[o], v) for o, v in expect.items() if d[o] != v}
    check(not bad, f'mapping: {len(expect)} bytes as expected {bad or ""}')
    check(d[:16] == b'LD TEST         ', 'name: padded to 16')
    check(len(d) == 248, 'patch length 248')

    # D1c: bank level scaling keeps the balance, loudest -> 127
    lv = [bytearray(248), bytearray(248)]
    lv[0][0x33], lv[1][0x33] = 100, 50
    g = j.level_gain([bytes(x) for x in lv])
    check((j.scale_level(bytes(lv[0]), g)[0x33], j.scale_level(bytes(lv[1]), g)[0x33])
          == (127, 64), 'amp level: bank scaled, loudest -> 127')

    # square wave picks PW / PWMDepth for CTRL1 / CTRL2
    sq = dict(BASE, OscPair_1_Waveform='0.66666669',
              OscPair_1_PW='0.35433072', OscPair_1_PWMDepth='0.5')
    d2 = j.to_patch(j.parse_preset(preset('SQ', sq))[0], 'SQ')
    check((d2[0x1E], d2[0x1F], d2[0x20]) == (4, 45, 64), 'OSC1 CTRL by waveform (square)')

    with tempfile.TemporaryDirectory() as tmp:
        bank = os.path.join(tmp, 'Test.jp8x')
        with zipfile.ZipFile(bank, 'w') as z:
            z.writestr('Jup-8000/User/Test/LD TEST', pre)
            z.writestr('Jup-8000/User/Test/PD PAIR  Upper', preset('PD PAIR  Upper', BASE))
            z.writestr('Jup-8000/User/Test/PD PAIR Lower',
                       preset('PD PAIR Lower', dict(BASE, Filter_CutoffFrequency='0.25')))
            z.writestr('Jup-8000/User/Test/Test.png', b'\x89PNG')
        out = io.StringIO()
        old = sys.stdout
        sys.stdout = out
        try:
            rc = j.main([bank, '-o', tmp])
        finally:
            sys.stdout = old
        check(rc == 0, 'main: runs')
        pats = j.read_sysex(os.path.join(tmp, 'Test_patches.syx'))
        perfs = j.read_sysex(os.path.join(tmp, 'Test_performances.syx'))
        check(len(pats) == 2 and [m[6:10].hex() for m in pats] == ['02000000', '02000100'],
              'patch file: 2 DT1s at 02 00 00 00 / 02 00 01 00')
        check([m[6:10].hex() for m in perfs] ==
              ['03000000', '03000800', '03001000', '03001100',
               '03004000', '03004172', '03004200', '03004372'],
              'perf file: common + upper + lower addresses (pair with stray space joined)')
        check(all((sum(m[6:-2]) + m[-2]) % 128 == 0 for m in pats + perfs), 'checksums')
        p_, pf = j.jp_patches(os.path.join(tmp, 'Test_performances.syx'))
        up, lo = pf['PD PAIR']
        check(up[0x29] == 100 and lo[0x29] == 32, 'perf: Upper/Lower land in 40 / 42')
        check(perfs[0][10 + 16] == 1 and perfs[0][10 + 0x12] == 0,
              'perf common: KEY MODE DUAL, PANEL SELECT UPPER')

    print(f'{len(FAILS)} failed')
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
