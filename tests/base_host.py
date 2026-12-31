#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
"""fm1-base's simulator behind Dinghy's command line (tests/host.c), so the tests that take a simulator as their argument
(xfer_test, seq_xfer_test, link_test ..) run on the fm1-base build as they are:

  FM1BASE_SIM=app/build/host/jt80x0_host tests/base_host.py OUT script.txt     -> OUT.syx, OUT.wav, OUT-<ms>.ppm, OUT.flash

Each event keeps its own time (tests/base_same.py moves them). Dinghy's lines "blob 0 saved (.. B)" are made from the flash,
looked at each half second, and "MIDI out" from fm1-base's own log."""
import os, sys, tempfile, shutil, subprocess
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import base_same as B

GAP = 30                                         # ms between a .syx file's messages (host.c SYX_GAP)
LOOK = 500                                       # ms between two looks at the flash
SLOT = (0x544F4C53 ^ 0x434E564D).to_bytes(4, "little")   # a whole slot's record (platform.c SLOT_MAGIC, STORE_MAGIC)
BOOT = 1000                                      # fm1-base's start is that much longer (the splash)


def main():
    out, text = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).read_text()
    sim = str(Path(os.environ["FM1BASE_SIM"]).resolve())
    ev, end, held = [], None, 0
    for line in text.splitlines():
        w = line.split("#")[0].split()
        if len(w) < 2 or not w[0].isdigit():
            continue
        t, k = int(w[0]), w[1]
        if k == "end":
            end = t
        elif k == "sx":
            ev.append((t, "sysex " + " ".join(w[2:]), 1))
        elif k == "syx":
            raw = Path(w[2]).read_bytes()
            for i, m in enumerate(x for x in raw.split(b"\xf0")[1:] if b"\xf7" in x):
                ev.append((t + GAP * i, "sysex " + (b"\xf0" + m[:m.index(0xF7) + 1]).hex(" "), 1))
        elif k == "shot":
            ev.append((t, f"shot s-{t}.png", 0))
        elif k == "keys":
            m = int(w[2], 0)
            for i in range(27):
                if (held ^ m) >> i & 1:
                    ev.append((t, f"key {i} {'down' if m >> i & 1 else 'up'}", 2))
            held = m
        else:                                   # base_same's words for the rest (a tap: down and up)
            ev += [(t + i, e[2], e[3]) for i, e in enumerate(B.events(line + "\n")[0])]
    ev.sort(key=lambda e: e[0])
    s, now, looks = ["master 4096", "sysex_log x.syx", "wav n.wav", "flash_dump 0.flash"], 40, [0]

    def until(t):
        nonlocal now
        while t > now:
            k = min(t, (now // LOOK + 1) * LOOK)
            s.append(f"wait {k - now}")
            now = k
            if now % LOOK == 0:
                looks.append(now)
                s.append(f"flash_dump {now}.flash")
    for t, cmd, cost in ev:
        until(t + BOOT)
        s.append(cmd)
        now += cost
    end = (end if end is not None else ev[-1][0] + 500) + BOOT
    until(end)
    looks.append(max(now, end) + 1)
    s += ["wavstop", "sysex_log off", f"flash_dump {looks[-1]}.flash"]
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / "s.txt").write_text("\n".join(s) + "\n")
        r = subprocess.run([sim, "s.txt", "."], capture_output=True, text=True, cwd=d)
        print(r.stdout + r.stderr)
        if r.returncode:
            return r.returncode
        for st, d1, d2 in B.midi_new((d / "midi_out.txt").read_text())[0]:
            print(f"     0 ms  MIDI out {st:02X} {d1} {d2}")
        b = (d / "0.flash").read_bytes()
        for t in looks[1:]:
            a, b = b, (d / f"{t}.flash").read_bytes()
            if a == b:
                continue
            for what, lo, n, size in (("settings", 0xFC000, 1, 0x1000), ("blob", 0xF4000, 8, 0x1000), ("slot", 0x97000, 32, 0x1000)):
                for i in range(n):
                    p = lo + i * size
                    if a[p:p + size] != b[p:p + size]:
                        whole = what == "slot" and b[p:p + 4] == SLOT
                        name = what if what != "slot" else "slot" if whole else "slot sector"
                        print(f"{t - BOOT:6} ms  {name} {i // 4 if whole else i} saved ({int.from_bytes(b[p + 4:p + 8], 'little')} B)")
        if (d / "x.syx").stat().st_size:
            shutil.copy(d / "x.syx", f"{out}.syx")
        shutil.copy(d / "n.wav", f"{out}.wav")
        shutil.copy(d / f"{looks[-1]}.flash", f"{out}.flash")
        for p in d.glob("s-*.png"):
            B.Image.open(p).convert("RGB").save(f"{out}-{p.stem[2:]}.ppm")
    return 0


if __name__ == "__main__":
    sys.exit(main())
