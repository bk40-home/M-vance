/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's extra filter types (Kris 2 Dec 2026: claude/jt80x0-jt-waves-filters-octctrl-proposal-2026-12-02.md, D2/D3),
 * chosen by FILTER TYPE values the JP never sends (byte 39):
 *   3 SH-101  the SH-101's IR3109 VCF and its resonance circuit (sh101_vcf.h, Kris's, as M-Vsynth2's filter type 5):
 *             one response (SLOPE is not used), its RES law, singing eased to SH101_SING_TRIM
 *   4 MOOG    (D3) the JT-8000's MoogLinear4 ladder (VAFilterCore.h)
 *   5 DIODE   (Kris 11 Dec: claude/jt80x0-diode-ms20-filters-proposal-2026-12-11.md) a 303-style diode ladder, four
 *             coupled stages, its feedback through a 150 Hz high-pass (the bass stays at high RES); SLOPE -24 / -12
 *   6 MS-20   (same proposal) the MS-20's Sallen-Key 2-pole, its band fed back through a tanh; SLOPE -12, and -24 shown
 *             as -18 (one more pole)
 * MOOG, DIODE and MS-20 step their coefficients per sample across a block when the cutoff or RESO moved (no 16-frame
 * steps on a fast sweep); SH-101 keeps its header's per-block coefficients (shared with M-Vsynth2 and S1Vave).
 * Both take the cutoff as the JP filter does, in JP knob codes with every modulation added (ENV, LFOs x OCT CTRL, KEY
 * FOLLOW), converted by the caller to semitones (MIDI note, Q8): one cutoff law for every type, so a type change keeps
 * the cutoff where it is and every modulation depth means the same thing (proposal decision 6a).
 *
 * FLOAT, on the AC79's single-precision FPU: mv_fltx.c is the one DSP file built with -mcpu=r3 -mfprev1 (tools/build.py,
 * as M-Vsynth2's vs_dsp.c and fk_touch_fpu.c), with this INTEGER-ONLY interface, so the integer engine around it is
 * built exactly as before and no float crosses a call. The state is opaque words here (the float layout is mv_fltx.c's
 * own: this header is read by files built without the FPU). On a computer (host tests, the web simulator) mv_voice.c
 * includes mv_fltx.c itself (MV_FLTX_APART 0).
 * Cost: only a voice whose patch picks type 3..6 runs it; every other patch never calls it. */
#pragma once
#include <stdint.h>

#define MV_FLTX_SH101 3u                        /* FILTER TYPE values (byte 39) */
#define MV_FLTX_MOOG  4u
#define MV_FLTX_DIODE 5u
#define MV_FLTX_MS20  6u
#define MV_FLTX_WORDS 32u

typedef struct { uint32_t w[MV_FLTX_WORDS]; } mv_fltx_t;   /* a voice's coefficients and state (mv_fltx.c) */

void mv_fltx_init(void);                        /* once, at engine start: the SH-101's diode and resonance tables */
void mv_fltx_reset(mv_fltx_t *f, uint32_t seed);   /* a voice from silence (its noise seeded apart from the others) */
/* type MV_FLTX_*, SLOPE and RESO bytes, the cutoff as a MIDI note in Q8 (any value: each type holds its own range);
 * buf: n frames in place, Q15 (32768 = a full-scale oscillator), out up to +-8 x (the voice gain follows) */
void mv_fltx_render(mv_fltx_t *f, uint32_t type, uint32_t slope, uint32_t reso, int32_t note_q8, int32_t *buf, uint32_t n);
