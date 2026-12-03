#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""OCT CTRL (byte 240, Kris 2 Dec 2026): tests/scripts/octctrl.txt plays program 1 (Pluck 01, ENV DEPTH +49) at OCT 127,
30 and 0. The energy above 400 Hz in each note's first 0.25 s (how far the envelope opened the filter) must fall in that order (3 dB a step at least).
Usage: python3 tests/octctrl_test.py build/host/mvance.wav"""
import sys, wave
import numpy as np

def notes(path):
    w = wave.open(path)
    fs, ch = w.getframerate(), w.getnchannels()
    x = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(float).reshape(-1, ch).mean(axis=1)
    out = []
    for t0 in (0.2, 1.6, 2.6):
        seg = x[int((t0 + 0.01) * fs): int((t0 + 0.26) * fs)] * np.hanning(int(0.25 * fs))
        sp = np.abs(np.fft.rfft(seg))
        f = np.fft.rfftfreq(len(seg), 1 / fs)
        out.append((float(10 * np.log10((sp[f > 400] ** 2).sum() + 1e-9)), float(np.sqrt((seg ** 2).mean()))))
    return out

if __name__ == "__main__":
    r = notes(sys.argv[1] if len(sys.argv) > 1 else "build/host/mvance.wav")
    for (c, rms), oct_ in zip(r, (127, 30, 0)):
        print(f"OCT {oct_:3d}: energy above 400 Hz {c:6.1f} dB  rms {rms:7.1f}")
    ok = r[0][0] > r[1][0] + 3 and r[1][0] > r[2][0] + 3 and all(rms > 50 for _, rms in r)
    print("octctrl_test:", "ok" if ok else "FAIL")
    sys.exit(0 if ok else 1)
