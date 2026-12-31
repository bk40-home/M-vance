#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
"""JT-80x0 on fm1-base against JT-80x0 on Dinghy, on this computer: each script of tests/scripts played on both
simulators, and compared: every screen it asks for, pixel for pixel; the sound, sample for sample; the MIDI sent; what is
saved (the flash, byte for byte). tests/run_base.sh builds both.

  python3 tests/base_same.py DINGHY_SIM FM1BASE_SIM OUTDIR [script ..]

The scripts are Dinghy's (tests/host.c), put into fm1-base's words here (base/host/plat_host.c). The two simulators take
an event at another point of an audio block, and fm1-base starts a second later (the splash). So here each event gets a
block of its own, the same number of blocks after power-on on both: the oscillators and LFOs, which run
from power-on, are then in the same place. Not compared: DEBUG's readings (this computer's load). HOME's scope is a
picture of the moment it was drawn at: a difference inside it alone is said, not failed. GLOBAL 2/2's USBHOST knob is
fm1-base's alone."""
import os, subprocess, sys, wave
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
from PIL import Image

BLOCK = 256 / 44.1                               # ms
OLD, NEW, AT = 2075, 2080, 0.25                 # ms, ms, blocks: where a script starts on the two (after the first save of
                                                 # the settings, 2 s from power-on), and an event in its block (early: a
                                                 # program change is played a pass later)
SETTLE = 6000                                    # ms after a script: what waits to be saved is
BTN = "OCT- OCT+ FX SEL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC".split()
ENC = "SELECT ALGO K1 K2 K3 K4 PRESET".split()
SKIP = {"smk37", "wheels", "faders"}             # the SMK-37's: it stays on Dinghy
LOAD = {("debug", None), ("ui_all", 7100)}       # screens with DEBUG's readings (this computer's load)

LATE = {"touch"}                                 # fm1-base's sensing lets a key go, then its pressure; fk_touch the other way
                                                 # round: the same messages in another order, the release a little softer


def events(text):
    """[(block, Dinghy's words, fm1-base's command, its cost in ms, the shot's name or None)], the end's block"""
    ev, end, held, seq = [], None, 0, 0
    for line in text.splitlines():
        w = line.split("#")[0].split()
        if len(w) < 2 or not w[0].isdigit():
            continue
        t, k, a = int(w[0]), w[1], w[2:]
        if k == "end":
            end = t
        elif k == "sx":
            ev.append((t, " ".join(["sx", *a]), "sysex " + " ".join(a), 1, None))
        elif k == "shot":
            ev.append((t, "shot", None, 0, t))
        elif k == "keys":
            m = int(a[0], 0)
            for i in range(27):
                if (held ^ m) >> i & 1:
                    held ^= 1 << i
                    ev.append((t, f"keys {held}", f"key {i} {'down' if m >> i & 1 else 'up'}", 2, None))
        else:
            n = [int(x, 0) for x in a]
            if k == "btn":
                ev.append((t, f"btndown {n[0]}", f"press {BTN[n[0]]}", 2, None))
                ev.append((t + 1, f"btnup {n[0]}", f"release {BTN[n[0]]}", 2, None))
            elif k in ("btndown", "btnup"):
                ev.append((t, f"{k} {n[0]}", f"{'press' if k == 'btndown' else 'release'} {BTN[n[0]]}", 2, None))
            elif k == "enc":
                ev.append((t, f"enc {n[0]} {n[1]}", f"spin {ENC[n[0]]} {n[1]}", 1, None))
            elif k in ("midi", "trs", "ble"):
                n += [0] * (3 - len(n))
                port = {"midi": "", "trs": "TRS ", "ble": "BLE "}[k]
                ev.append((t, f"{k} {n[0]} {n[1]} {n[2]}", f"midi {port}{n[0]:02X} {n[1]:02X} {n[2]:02X}", 2, None))
            elif k == "clock":
                word = {1: ("midi", ""), 2: ("trs", "TRS "), 3: ("ble", "BLE ")}[n[2] if len(n) > 2 else 1]
                ev += [(t + i * 2500 // n[0], f"{word[0]} 248 0 0", f"midi {word[1]}F8 00 00", 2, None) for i in range(n[1])]
            elif k == "touch":
                ev.append((t, f"touch {n[0]} {n[1]} {n[2] if len(n) > 2 else 0}",
                           f"key {n[0]} down {n[1]} {n[2] if len(n) > 2 else 0}" if n[1] else f"key {n[0]} up", 2, None))
            else:
                sys.exit(f"base_same: no words for: {line}")
    ev.sort(key=lambda e: e[0])
    out, block = [], -1
    for t, *e in ev:
        block = max(block + 1, int(t / BLOCK))
        out.append((block, *e))
    return out, max(block + 1, int((end or ev[-1][0] + 500) / BLOCK))


def ms(block):
    return int((block + AT) * BLOCK)


def scripts(text):
    ev, end = events(text)
    old = [f"{ms(b) + OLD} {o}" for b, o, _, _, s in ev] + [f"{ms(end) + OLD + SETTLE} end"]
    new, now = ["master 4096", "wav n.wav"], 40
    for b, _, cmd, cost, s in ev:
        t = ms(b) + NEW
        if s is not None:                       # three, over the time a redraw may take
            t -= 1
            for i in range(3):
                new += [f"wait {t + 4 * i - now}", f"shot n-{s}-{i}.png"] if t + 4 * i > now else [f"shot n-{s}-{i}.png"]
                now = max(now, t + 4 * i)
            continue
        if t > now:
            new.append(f"wait {t - now}")
            now = t
        new.append(cmd)
        now += cost
    new += [f"wait {ms(end) + NEW + SETTLE - now}", "wavstop", "flash_dump n.flash", "expect clocks_out 999999"]   # (the last: to read the count)
    return "\n".join(old) + "\n", "\n".join(new) + "\n", [(s, ms(b) + OLD) for b, _, _, _, s in ev if s is not None]


def rgb565(path):
    a = np.asarray(Image.open(path).convert("RGB")).astype(float)
    return np.rint(a * np.array([31, 63, 31]) / 255).astype(int)


def sound(path):
    w = wave.open(str(path))
    return np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, w.getnchannels())[:, :2].astype(int)


def same_sound(o, n):
    """fm1-base's WAV is half the level (its headroom): its lowest bit is Dinghy's second. (worst difference, its place)"""
    best = None
    for lag in range(-16 * 256, 16 * 256 + 1, 256):
        a, b = o[max(0, -lag):], n[max(0, lag):]
        m = min(len(a), len(b))
        d = np.abs(a[:m] - 2 * b[:m]).max(-1)
        r = (int(d.max()), int((d > 2).argmax()) if d.max() > 2 else -1)
        if best is None or r[0] < best[0]:
            best = r
        if best[0] <= 2:
            break
    return best


def midi_old(text):
    msg, clk = [], 0
    for ln in text.splitlines():
        w = ln.split()
        if " MIDI out " in ln:
            msg.append((int(w[4], 16), int(w[5]) & 127, int(w[6]) & 127))
        elif " MIDI clock " in ln and w[4] != "flush":
            if w[4] == "F8":
                clk += 1
            else:
                msg.append((int(w[4], 16), 0, 0))
    return msg, clk


def midi_new(text, log=""):
    """what went to USB; the clocks (fm1-base counts them apart) from its answer to expect"""
    msg, clk = [], int(log.split("clocks_out == 999999, got")[1].split()[0]) if log else 0
    for ln in text.splitlines():
        w = ln.split()
        if len(w) < 5 or "USB" not in ln:
            continue
        m = tuple(int(x, 16) for x in w[2:5])
        if m[0] != 0xF8:
            msg.append(m)
    return msg, clk


def one(dinghy, base, out, name):
    """one script on both: (its screens, 1 when something differs)"""
    text = (Path(__file__).resolve().parent / "scripts" / f"{name}.txt").read_text()
    d = Path(out) / name
    d.mkdir(parents=True, exist_ok=True)
    for p in d.iterdir():
        p.unlink()
    old, new, want = scripts(text)
    (d / "old.txt").write_text(old), (d / "new.txt").write_text(new)
    o = subprocess.run([dinghy, "o", "old.txt"], capture_output=True, text=True, cwd=d)
    n = subprocess.run([base, "new.txt", "."], capture_output=True, text=True, cwd=d)
    (d / "old.log").write_text(o.stdout + o.stderr), (d / "new.log").write_text(n.stdout + n.stderr)
    if o.returncode or "clocks_out ==" not in n.stdout or n.stdout.count("FAIL expect") != 1:
        print(f"{name:<12} did not run: {d}/old.log, new.log", flush=True)
        return 0, 1
    say, live = [], []
    for s, t in want:
        a = rgb565(d / f"o-{t}.ppm")
        m = min((np.abs(a - rgb565(d / f"n-{s}-{i}.png")).max(-1) > 0 for i in range(3)), key=lambda x: x.sum())
        if not m.any() or (name, None) in LOAD or (name, s) in LOAD:
            continue
        ys, xs = np.nonzero(m)
        if xs.min() > 180 and ys.min() > 129 and (a[134:214, 184:238] != a[134, 184]).any(-1).sum() < 40:
            continue                             # GLOBAL 2/2's KNOB 4: USBHOST, on fm1-base only (an empty cell on Dinghy)
        if xs.min() >= 10 and xs.max() < 230 and ys.min() >= 40 and ys.max() < 125:
            live.append(f"the scope at {s}")
        else:
            say.append(f"screen at {s} ms ({int(m.sum())} px)")
    worst, at = same_sound(sound(d / "o.wav"), sound(d / "n.wav"))
    (m0, c0), (m1, c1) = midi_old(o.stdout), midi_new((d / "midi_out.txt").read_text(), n.stdout)
    if name in LATE and worst <= 200 and sorted(m0) == sorted(m1):
        m1, worst = m0, 0
        live.append("the pressure's way back to 0")
    if worst > 2:
        say.append(f"sound ({worst} at {at / 44100 - OLD / 1000:.3f} s)")
    if m0 != m1:
        k = next((i for i, (x, y) in enumerate(zip(m0, m1)) if x != y), min(len(m0), len(m1)))
        say.append(f"MIDI out ({len(m0)} / {len(m1)} messages, the first other one {k})")
    if abs(c0 - c1) > 1:
        say.append(f"clocks out ({c0} / {c1})")
    f0, f1 = (np.frombuffer((d / f).read_bytes(), np.uint8) for f in ("o.flash", "n.flash"))
    saved = 0
    for lo, hi in ((0x97000, 0xB7000), (0xF4000, 0xFD000)):
        saved += int((f0[lo:hi:4096] != 255).sum())
        w = np.nonzero(f0[lo:hi] != f1[lo:hi])[0]
        if len(w):
            say.append(f"flash ({len(w)} B, from {lo + w[0]:#x})")
    print(f"{name:<12} {len(want):3} screens, {len(m0):3} MIDI, {c0:4} clocks, {saved:2} sectors saved   " + ("ok" if not say else "DIFFER: " + "; ".join(say))
          + (f"  (not compared: {', '.join(live)})" if live else ""), flush=True)
    return len(want), int(bool(say))


def main():
    dinghy, base, out = (str(Path(p).resolve()) for p in sys.argv[1:4])
    here = Path(__file__).resolve().parent / "scripts"
    names = sys.argv[4:] or sorted(p.stem for p in here.glob("*.txt") if p.stem not in SKIP)
    with ThreadPoolExecutor(int(os.environ.get("JOBS") or os.cpu_count() or 1)) as ex:
        done = list(ex.map(lambda name: one(dinghy, base, out, name), names))
    shots, bad = (sum(x) for x in zip(*done))
    print(f"base_same: {len(names)} scripts, {shots} screens, {bad} differ")
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
