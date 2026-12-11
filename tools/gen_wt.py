#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""JT-80x0 wavetables (Kris 2 Dec 2026: claude/jt80x0-jt-waves-filters-octctrl-proposal-2026-12-02.md): the banks of
tools/wt/wt.txt -> firmware/gen/mv_wt.h, the table WAVE WT reads, its bank the oscillator's TABLE (mv_osc.c MV_W_WT; the TABLE names: gen_params.py).

Each wave is one single cycle (a .wav file of any length, or an array of the JT-8000's generated AKWF headers). It is
made band-limited ONCE here, as JT-80x0's other table (JvTRI) is: its spectrum (FFT) cut to each level's top harmonic and
resynthesised at that level's power-of-two length, DC removed, so the oscillator reads it with shifts and picks the level
by pitch (no harmonic above fs/2 below ~11 kHz). One scale per wave (its loudest level at full scale), so a wave keeps
its shape between levels and the waves of a bank are all equally loud.

  levels  0..6: 256 / 128 / 64 / 32 / 32 / 32 / 32 samples, top harmonic 127 / 63 / 31 / 15 / 8 / 4 / 2
  size    576 samples a wave (1152 B of flash): 16 waves 18 KB

  python3 tools/gen_wt.py [--akwf <JT-8000 src/data/akwf>]   (default: ../Jteensy8000/src/data/akwf beside this repo)
                          [--list <wt.txt>] [--out <mv_wt.h>]  (defaults: tools/wt/wt.txt -> firmware/gen/mv_wt.h;
                                                                tools/audition.py wt uses them for a scratch build)

WAV input (Kris 4 Dec 2026, wavetables/wt-pack-proposal-2026-12-04.md A1): 16 / 24 / 32-bit PCM or 32 / 64-bit float,
any channels (the first is used). A file with a Serum `clm ` chunk ("<!>2048 ...") holds FRAMES of that many samples
(a multi-cycle wavetable); any other file is one single cycle of its whole length (as before). On a wave line, `@`
picks frames, each one a wave of the bank, in the order given:
  ARP_Saw.wav               frame 0 (a single-cycle file: its one cycle)
  ARP_Saw.wav @ 3           frame 3
  ARP_Saw.wav @ 0,7,12      those frames
  ARP_Saw.wav @ 0-255/32    0, 32, 64 .. 224 (a range, optional /step; both ends counted from 0)
  ARP_Saw.wav @ even 8      8 frames evenly spaced, first and last included (a morph table's shape kept)
  ARP_Saw.wav @ all         every frame (the bank's 32-wave limit still holds)
  ARP_Saw.wav @ best 8      the 8 frames whose straight crossfades come closest to every frame of the file (Kris 10 Dec
                            2026, claude/jt80x0-wt-viewer-proposal-2026-12-10.md W2): first and last always kept, more
                            frames where the table changes fast; N >= the file's frames: all. Alone on its line
Items mix: `@ 0, 10-20/5, 255` (not with `best`).

`best N` (best_pick): each frame's wave as built (level 0, 256 samples, int16: what the FM-1 plays), y_f. Kept frames
a < b stand for the frames between them as the crossfade (1-t) y_a + t y_b, t = (f-a)/(b-a); a span's cost is the sum
of |y_f - crossfade|^2 over its frames, from the exact integer Gram matrix y_i . y_j. Dynamic programming finds the N
frames (0 and the last among them) with the least total. sim/wt-panel.js bestPick() does the same sums in the same
order, so the page and this script pick the same frames (sim/wt-panel-test.mjs checks).
"""
import argparse, re, struct, sys
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
# the bank list: a LOCAL factory list wins when it exists (Kris 8 Dec 2026: factory_wt.bat writes it, from the editor's
# Export; tools/wt/local/ is git-ignored, so a set not cleared for publishing never enters the repo's list). Without
# it: the published defaults. tools/gen_params.py picks the same file (its TABLE names)
LOCAL_LIST = ROOT / "tools/wt/local/factory.txt"
LIST = LOCAL_LIST if LOCAL_LIST.exists() else ROOT / "tools/wt/wt.txt"
OUT = ROOT / "firmware/gen/mv_wt.h"
LENS = [256, 128, 64, 32, 32, 32, 32]
HARM = [127, 63, 31, 15, 8, 4, 2]          # (below each length's Nyquist bin)


def fail(m):
    sys.exit(f"gen_wt: {m}")


def read_wav(p):
    """-> (frames, n): an array of shape (frames, n) of the file's first channel, full scale 1.0. Its own RIFF walk
    (Python's wave module reads PCM only; Serum tables are float). A `clm ` chunk "<!>N" sets the frame length N;
    without one the whole file is one frame. 16-bit PCM scales by 1/32768 exactly as the 16-bit-only reader did, so
    existing banks build byte for byte the same."""
    try:
        d = Path(p).read_bytes()
    except OSError as e:
        fail(f"{p}: {e.strerror}")
    if len(d) < 12 or d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        fail(f"{p}: not a RIFF WAVE file")
    fmt = data = None
    flen = 0
    i = 12
    while i + 8 <= len(d):                              # the chunks: id, length, body (padded to even)
        cid, n = d[i:i + 4], struct.unpack_from("<I", d, i + 4)[0]
        body = d[i + 8:i + 8 + n]
        if cid == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", body)   # tag, channels, rate, bytes/s, block, bits
            if fmt[0] == 0xFFFE and len(body) >= 26:    # WAVE_FORMAT_EXTENSIBLE: the real tag is the sub-format's
                fmt = (struct.unpack_from("<H", body, 24)[0],) + fmt[1:]
        elif cid == b"data":
            data = body
        elif cid == b"clm ":                            # Serum: "<!>2048 ..." = samples a frame
            m = re.match(rb"<!>(\d+)", body)
            flen = int(m.group(1)) if m else 0
        i += 8 + n + (n & 1)
    if fmt is None or data is None:
        fail(f"{p}: no fmt or data chunk")
    tag, ch, bits = fmt[0], fmt[1], fmt[5]
    if tag == 1 and bits == 16:
        x = np.frombuffer(data[:len(data) // 2 * 2], "<i2").astype(float) / 32768.0
    elif tag == 1 and bits == 24:
        b = np.frombuffer(data[:len(data) // 3 * 3], np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        x = np.where(v >= 1 << 23, v - (1 << 24), v).astype(float) / 8388608.0
    elif tag == 1 and bits == 32:
        x = np.frombuffer(data[:len(data) // 4 * 4], "<i4").astype(float) / 2147483648.0
    elif tag == 3 and bits in (32, 64):
        x = np.frombuffer(data[:len(data) // (bits // 8) * (bits // 8)], "<f4" if bits == 32 else "<f8").astype(float)
    else:
        fail(f"{p}: format tag {tag}, {bits}-bit: 16/24/32-bit PCM or 32/64-bit float only")
    x = x[:len(x) // ch * ch].reshape(-1, ch)[:, 0]
    if flen <= 0:
        flen = len(x)                                   # a single cycle: the whole file
    if flen < 2 or len(x) < flen:
        fail(f"{p}: {len(x)} samples, frames of {flen}")
    if len(x) % flen:
        print(f"gen_wt: {p}: {len(x) % flen} samples past the last whole frame of {flen}, ignored", file=sys.stderr)
    return x[:len(x) // flen * flen].reshape(-1, flen), flen


def best_pick(frames, n):
    """`best N` (see the docstring): the N frame indices, ascending. frames: the file's frames (read_wav)."""
    nf = len(frames)
    if n >= nf:
        return list(range(nf))
    y = np.array([levels(x)[0] for x in frames], dtype=np.int64)    # level 0 as built: 256 samples, int16 values
    G = (y @ y.T).astype(float)                         # exact (|y . y| < 2^53), then the same doubles as the page's
    C = np.zeros((nf, nf))                              # C[a, b]: the span a..b's cost (b = a + 1: nothing between)
    for a in range(nf - 1):
        for b in range(a + 2, nf):
            f = np.arange(a + 1, b)
            t = (f - a) / (b - a)
            u = 1.0 - t
            e = G[f, f] + u * u * G[a, a] + t * t * G[b, b] - 2 * u * G[f, a] - 2 * t * G[f, b] + 2 * t * u * G[a, b]
            C[a, b] = np.cumsum(e)[-1]                  # summed left to right, as the page sums
    D = np.full(nf, np.inf)
    D[0] = 0.0                                          # D[j]: the least cost of k + 1 kept frames from 0, the last j
    back = []
    for k in range(1, n):
        E, P = np.full(nf, np.inf), np.zeros(nf, int)
        for j in range(k, nf):
            cand = D[k - 1:j] + C[k - 1:j, j]
            i = int(np.argmin(cand))                    # the first of equal costs, as the page's strict <
            E[j], P[j] = cand[i], k - 1 + i
        D = E
        back.append(P)
    out, j = [nf - 1], nf - 1
    for P in reversed(back):
        j = int(P[j])
        out.append(j)
    return out[::-1]


def pick(spec, nf, where, frames=None):
    """`@` spec -> frame indices (see the docstring); every one checked against the file's nf frames. `best N` needs
    the frames themselves."""
    m = re.fullmatch(r"\s*best\s+(\d+)\s*", spec)
    if m:
        k = int(m.group(1))
        if k < 2:
            fail(f"{where}: best {k}: a bank needs 2 waves at least")
        if frames is None:
            fail(f"{where}: best {k}: picks frames of a .wav only")
        return best_pick(frames, k)
    out = []
    for it in (s.strip() for s in spec.split(",")):
        m = re.fullmatch(r"even\s+(\d+)", it)
        if m:
            k = int(m.group(1))
            if not 1 <= k <= nf:
                fail(f"{where}: even {k}: the file has {nf} frames")
            out += [0] if k == 1 else [round(j * (nf - 1) / (k - 1)) for j in range(k)]
            continue
        if it == "all":
            out += list(range(nf))
            continue
        if re.fullmatch(r"best\b.*", it):
            fail(f"{where}: `best N` stands alone on its line, not with other picks")
        m = re.fullmatch(r"(\d+)(?:\s*-\s*(\d+))?(?:\s*/\s*(\d+))?", it)
        if not m:
            fail(f"{where}: can't read frame pick {it!r}")
        a = int(m.group(1))
        b = int(m.group(2)) if m.group(2) else a
        s = int(m.group(3)) if m.group(3) else 1
        if b < a or s < 1:
            fail(f"{where}: {it!r}: range runs backwards or step < 1")
        out += list(range(a, b + 1, s))
    for f in out:
        if not 0 <= f < nf:
            fail(f"{where}: frame {f}: the file has {nf} (0..{nf - 1})")
    return out


_hdr = {}


def read_akwf(akwf, ref):
    folder, name = ref.split("/", 1)
    if folder not in _hdr:
        txt = "".join(p.read_text() for p in sorted((akwf / folder).glob("*_Tables_Part*.h")))
        _hdr[folder] = {m[1]: m[2] for m in re.finditer(r"int16_t (\w+)\[\d+\][^{]*\{([^}]*)\}", txt)}
    if name not in _hdr[folder]:
        fail(f"{ref}: no such array in {akwf / folder}")
    return np.array([int(v) for v in _hdr[folder][name].replace("\n", " ").split(",") if v.strip()], float) / 32768.0


def levels(x):
    X = np.fft.rfft(x) / len(x)                         # one cycle: bin k = harmonic k
    out = []
    for n, h in zip(LENS, HARM):
        Y = np.zeros(n // 2 + 1, complex)
        k = min(h, len(X) - 1, n // 2 - 1)
        Y[1:k + 1] = X[1:k + 1]                         # DC out, harmonics 1..h
        out.append(np.fft.irfft(Y * n, n))
    peak = max(np.abs(l).max() for l in out)
    if peak == 0:                                       # a silent (or DC-only) frame, e.g. a table's fade-in frame 0:
        return [np.zeros(n, int) for n in LENS]         # it plays silence (as sim/wt-panel.js), not NaN garbage
    out = [np.round(l / peak * 32767).astype(int) for l in out]
    for l, h in zip(out, HARM):                         # self-check: nothing past the level's top harmonic but rounding
        sp = np.abs(np.fft.rfft(l))
        if len(sp) > h + 1 and 20 * np.log10(sp[h + 1:].max() / sp.max() + 1e-12) > -70:
            fail(f"a level of {len(l)} samples has energy past harmonic {h}")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--akwf", default=str(ROOT.parent / "Jteensy8000/src/data/akwf"))
    ap.add_argument("--list", default=str(LIST), help="the bank list (default tools/wt/local/factory.txt if it exists, "
                                                      "else tools/wt/wt.txt)")
    ap.add_argument("--out", default=str(OUT), help="the header written (default firmware/gen/mv_wt.h)")
    ap.add_argument("--only", type=int, default=0, metavar="N",
                    help="keep only bank N (1 = the list's first): tools/audition.py wt, one bank a build at TABLE 0")
    a = ap.parse_args()
    akwf = Path(a.akwf)
    lst, out = Path(a.list).resolve(), Path(a.out).resolve()
    if lst == LOCAL_LIST.resolve():
        print(f"gen_wt: the LOCAL factory list {LOCAL_LIST.relative_to(ROOT)} (factory_wt.bat off: back to tools/wt/wt.txt)")
    banks = []
    for ln in lst.read_text().splitlines():
        ln = ln.split("#", 1)[0].strip()
        if not ln:
            continue
        if ln.startswith("[") and ln.endswith("]"):
            banks.append((ln[1:-1], []))
        elif not banks:
            fail("a wave before the first [BANK]")
        else:
            ref, _, spec = (s.strip() for s in ln.partition("@"))   # "<file or AKWF array> [@ frames]"
            if ref.lower().endswith(".wav"):
                p = Path(ref) if Path(ref).is_absolute() else lst.parent / ref
                fr, _ = read_wav(p)
                for f in pick(spec, len(fr), ref, fr) if spec else [0]:
                    banks[-1][1].append((f"{ref} @ {f}", fr[f]))
            elif spec:
                fail(f"{ref}: `@` picks frames of a .wav only")
            else:
                banks[-1][1].append((ln, read_akwf(akwf, ln)))
    if not banks:
        fail("no banks")
    if a.only:
        if not 1 <= a.only <= len(banks):
            fail(f"--only {a.only}: the list has {len(banks)} banks")
        banks = [banks[a.only - 1]]
    for nm, ws in banks:
        if not 2 <= len(ws) <= 32:
            fail(f"[{nm}]: {len(ws)} waves (2..32)")
    spf = sum(LENS)
    off = [sum(LENS[:i]) for i in range(len(LENS))]
    data, first, n = [], [], []
    for nm, ws in banks:
        first.append(len(data) // spf)
        n.append(len(ws))
        for _, x in ws:
            for l in levels(x):
                data.extend(l.tolist())
    L = ["/* SPDX-License-Identifier: GPL-3.0-only */",
         "/* GENERATED by tools/gen_wt.py from tools/wt/wt.txt: JT-80x0's wavetables (OSC1 WT n = WAVE 7 + n, OSC2 WAVE 4 + n;",
         " * Kris 2 Dec 2026). Each wave band-limited at 7 levels (gen_wt.py says how); a bank's waves in SCAN order. */",
         "#pragma once", "#include <stdint.h>", "",
         f"#define MV_WT_BANKS {len(banks)}u", f"#define MV_WT_LEVELS {len(LENS)}u",
         f"#define MV_WT_SPF {spf}u              /* samples a wave (all levels) */",
         "static const uint16_t MV_WT_OFF[MV_WT_LEVELS] = {" + ", ".join(map(str, off)) + "};",
         "static const uint8_t MV_WT_LOG2[MV_WT_LEVELS] = {" + ", ".join(str(int(np.log2(v))) for v in LENS) + "};",
         "static const uint16_t MV_WT_HARM[MV_WT_LEVELS] = {" + ", ".join(map(str, HARM)) + "};   /* top harmonic kept */",
         "static const uint8_t MV_WT_N[MV_WT_BANKS] = {" + ", ".join(map(str, n)) + "};   /* waves a bank: " +
         ", ".join(f"{nm} {k}" for (nm, _), k in zip(banks, n)) + " */",
         "static const uint16_t MV_WT_FIRST[MV_WT_BANKS] = {" + ", ".join(map(str, first)) + "};   /* its first wave */",
         f"static const int16_t MV_WT_TAB[{len(data)}] = {{"]
    for i in range(0, len(data), 16):
        L.append("    " + ", ".join(map(str, data[i:i + 16])) + ",")
    L += ["};", ""]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(L), encoding="utf-8")
    shown = out.relative_to(ROOT) if out.is_relative_to(ROOT) else out
    print(f"gen_wt: {len(banks)} banks, {len(data) // spf} waves, {len(data) * 2} B -> {shown}")


if __name__ == "__main__":
    main()
