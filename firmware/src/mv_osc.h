/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance oscillators, fixed point: the JP-8080's closed-form waves, ported from the JT-8000's OscCore
 * (Kris Bishop, MIT) and checked against it sample by sample (tools/compare/cmp_osc.cpp).
 *
 *   SQR (PWM)     band-limited pulse, JP width law: width = 50 % + 47.2 % * CTRL1 / 127 (95 % cap), the
 *                 DC of the width removed (the JP's AC-coupled pulse)
 *   SAW (JvSAW)   measured SHAPE law: y = G * (2ph - 1) - beta(k) * 4pi^2/3 * G * ph (ph - 1/2)(ph - 1)
 *   TRIANGLE MOD  measured law: y = wrap(g(k) * tri(ph)), four wrap jumps a cycle, each band-limited
 *   TRIANGLE (JvTRI)  the JT's measured SHAPE morph table, reduced to 60 KB (firmware/gen/mv_jvtri.h): mip level
 *                 by pitch, linear in the cycle, linear between the two SHAPE frames around k (the JT's
 *                 renderTable), on the JT's 33-frame axis
 *   AJSAW         the Alpha Juno PWM saw (JT-80x0's own, Kris 10 Dec): a saw switched to 0 while a pulse at twice the
 *                 pitch is low (low first in each half cycle, for PW of it), four band-limited jumps a cycle
 * Band limiting is polyBLEP (one 32-bit division per edge, only within a frame of it), as on the JT.
 *
 * Phase is Q32 (one cycle = 2^32, wraps by itself); output Q15. A wave's shape is set once a block
 * (mv_osc_shape); render writes n frames into out[] (=, not +=). */
#pragma once
#include <stdint.h>
#include "mv_fixed.h"
#include "mv_build.h"                            /* MV_JFBK_LEN */

typedef struct {
    uint32_t ph;                                /* phase, Q32 */
    uint32_t inc;                               /* phase step per frame, Q32 (mv_pitch_inc) */
    /* per-block shape state, set by mv_osc_shape for the wave in use */
    uint32_t pw;                                /* SQR: width as a phase, Q32. AJSAW: the gate's PW (d), Q32 */
    int32_t dc;                                 /* SQR, AJSAW: the width's DC (Q15), subtracted */
    int32_t saw_c;                              /* JvSAW: beta * 4pi^2/3 * G, Q16 */
    int32_t tri_g;                              /* Tri-mod: gain g, Q16 */
    uint32_t tri_p[4];                          /* Tri-mod: the four wrap phases, Q32 */
    const int16_t *ta, *tb;                     /* JvTRI: this level of the two frames around SHAPE */
    int32_t tm;                                 /* JvTRI: position between them, Q14 */
    uint32_t tlog2;                             /* JvTRI: log2 of the level's length */
    uint8_t wtb;                                /* WT: the bank (the patch's TABLE, 0 = the first), set by the voice
                                                   before mv_osc_shape */
    uint8_t wm, wa;                             /* WT: WARP (MV_WARP_*) and AMOUNT (0..127), set by the voice before
                                                   mv_osc_shape (Kris 11 Dec, warp stage 2) */
    uint8_t wme;                                /* the warp in use: wm, or 0 (OFF) when AMOUNT is 0 */
    uint32_t wk, wk2, wq;                       /* its constants (mv_osc_shape): SYNC ratio / PWM / ASYM slopes, Q16;
                                                   PWM's end, ASYM's break, Q32 */
    int32_t wb, wd;                             /* BEND's bend, Q15 (+-); the window's depth / MIRROR's mix, Q15 */
} mv_osc_t;

/* WT's WARP (Kris 11 Dec 2026, claude/jt80x0-wt-warp-phase-proposal-2026-12-09.md, stage 2): where the table is read,
 * p (0..1) -> q, a = AMOUNT / 127. Our own design: the names say what each does (Serum's / Shrub's list), no code of
 * theirs. AMOUNT 0 is the plain wave in every mode (the reader as OFF). The mip level steps down by the warp's
 * steepest squeeze, so its harmonics stay under fs / 2 (the hard edges of SYNC and PWM alias, as in any synth).
 *   SYNC          q = frac(p (1 + 15 a)): self-sync, up to 16x
 *   SYNC WIN      SYNC, x a sin^2 window over the cycle (depth: full from AMOUNT 16): the reset softened
 *   SYNC 1/2 WIN  SYNC, the window on the second half only
 *   BEND+ / BEND- q = p + b p (1 - p), b = +a / -a: the wave crowded toward its start / end
 *   BEND+-        the same in each half, + then - (an S)
 *   PWM           the cycle squeezed into 1 - 0.98 a, the rest held at its start value
 *   ASYM+ / ASYM- the middle moved to m = 1/2 -+ 0.49 a: two straight segments (CZ-style phase distortion)
 *   ASYM+-        ASYM+ in the first half, ASYM- in the second
 *   MIRROR        the wave crossfaded (a) with itself read forward then back, twice as fast
 * Stage 3 (Kris 11 Dec), on the output, not the phase:
 *   FLIP          the cycle after 1 - a turned upside down (a = 1: all of it, which sounds as the plain wave)
 *   QUANT         the level in steps: 128 at AMOUNT 1 down to 2 at 127, halving every ~21 (a bit-crush) */
enum { MV_WARP_OFF, MV_WARP_SYNC, MV_WARP_SYNCW, MV_WARP_SYNCH, MV_WARP_BENDP, MV_WARP_BENDM, MV_WARP_BENDPM,
       MV_WARP_PWM, MV_WARP_ASYMP, MV_WARP_ASYMM, MV_WARP_ASYMPM, MV_WARP_MIRROR, MV_WARP_FLIP, MV_WARP_QUANT,
       MV_WARP_N };

enum { MV_W_SQR, MV_W_SAW, MV_W_TRIMOD, MV_W_JVTRI, MV_W_SINE, MV_W_WT, MV_W_AJSAW };   /* the waves mv_osc_render
                                                   draws. JT-80x0's own (Kris 2 Dec): SINE (the JT's Wave::Sine: no
                                                   shape, CTRL1 / CTRL2 unused); WT, a wavetable bank (mv_osc_t.wtb,
                                                   firmware/gen/mv_wt.h): CTRL1 SCANs its waves, crossfading
                                                   neighbours, read as JvTRI is (level by pitch, linear in the cycle
                                                   and between waves). AJSAW (Kris 10 Dec): the Alpha Juno's PWM saw,
                                                   the saw gated off by a pulse at twice the pitch (alphaOsc's 87123
                                                   model): CTRL1 PW 0..127/128 (0 = a plain saw), DC removed */

/* shape for a wave from its CTRL1 byte (0..127) plus a signed modulation in Q15 of the knob's range
 * (LFO1 via CTRL2: 0 = none). Control rate; for JvTRI after inc is set (the mip level follows the pitch). */
void mv_osc_shape(mv_osc_t *o, uint32_t wave, uint32_t ctrl1, int32_t mod_q15);
void mv_osc_render(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n);
/* the screens' picture of a WT bank (mv_kui.c): its wave at SCAN ctrl1 (0..127), phase ph16 (0..65535), Q14 (+-16384) */
int32_t mv_wt_draw(uint32_t bank, uint32_t ctrl1, uint32_t ph16);
/* the OSC pages' whole-TABLE stack (mv_kui.c, Kris 8 Dec): mv_wt_n, the waves in bank (0 without tables); mv_wt_frame,
 * wave j of it (held to the last) at phase ph16, Q14, unblended; mv_wt_pos, where an oscillator playing bank reads it
 * now (SCAN with LFO1 -> SCAN), in waves Q8, or MV_WT_NOPOS when it is not reading that bank. All follow the
 * AUDITION bank as mv_wt_draw does. Main loop; mv_wt_pos only reads what the ISR left in the oscillator */
#define MV_WT_NOPOS 0xFFFFFFFFu
uint32_t mv_wt_n(uint32_t bank);
int32_t mv_wt_frame(uint32_t bank, uint32_t j, uint32_t ph16);
/* the same, WARPed (warp MV_WARP_*, amount 0..127) as an oscillator reads it: the stack's lit wave (Kris 11 Dec) */
int32_t mv_wt_frame_warp(uint32_t bank, uint32_t j, uint32_t ph16, uint32_t warp, uint32_t amount);
uint32_t mv_wt_pos(const mv_osc_t *o, uint32_t bank);
/* the AUDITION bank (mv_build.h MV_WT_AUD; Kris 7 Dec, wavetables A2): waves in RAM, laid out as mv_wt.h's (each wave
 * *spf int16 samples, its 7 levels at MV_WT_OFF), at most *max waves. mv_wt_aud_buf: where to write them (spf, max
 * may be NULL). mv_wt_aud_set(n): n = 2..max waves now in it, played by every WT oscillator whatever its TABLE (and
 * drawn so); 0 (or any other n): off, the TABLEs play again. Write the waves first, then set n; between the app's
 * passes only (the simulator's JavaScript calls are) */
#define MV_WT_AUD_MAX 32u
int16_t *mv_wt_aud_buf(uint32_t *spf, uint32_t *max);
void mv_wt_aud_set(uint32_t n);
/* X-MOD carrier: the step of frame i is inc + dinc[i] (any sign: through-zero FM runs the phase backwards) */
void mv_osc_render_fm(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n, const int32_t *dinc);
/* hard-sync slave: frame i restarts at phase reset[i] (the master wrapped inside it), MV_NO_RESET = run on.
 * The reset itself is not band-limited, as on the JT (JT_SYNC_ANTIALIAS 0). */
#define MV_NO_RESET 0xFFFFFFFFu
void mv_osc_render_sync(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n, const uint32_t *reset);

/* ---- Super Saw (OSC1 wave 0): the JT-8000's SupersawOsc (Szabo 2010 + the JP mix law measured on the JE-8086),
 * fixed point and checked against it sample by sample (tools/compare/cmp_ssaw.cpp).
 *   seven NAIVE saws (their aliasing is the JP's "air", Szabo 3.4), at f x (1 + offset_i x depth(DETUNE)),
 *   offsets Szabo table 1, depth from the 256-entry detune LUT (MV_SSAW_DETUNE_Q24);
 *   gains: centre -0.55366 m + 0.99785, EACH side -0.73764 m^2 + 1.2841 m + 0.044372 (m = MIX), no compensation;
 *   a one-pole high-pass at the note's own frequency (Szabo 3.3), then x 0.71 and a +-3 safety bound.
 * Random phases on every key (required: the per-note variation is the sound). DETUNE = CTRL1, MIX = CTRL2.
 * Cost a frame: 7 phase adds, 6 adds, 2 multiplies for the gains, then the high-pass (2). Sum and high-pass Q24. */
typedef struct {
    uint32_t ph[7], inc[7];                     /* phases and steps, Q32 */
    int32_t gc, gs;                             /* centre / side gain, Q15 */
    uint32_t hpa;                               /* high-pass alpha = 1 / (1 + 2 pi f / fs), Q31 */
    int32_t hx, hy;                             /* high-pass state: last input and output, Q24 */
    uint32_t rng;                               /* xorshift32 for the key phases */
    uint32_t key_inc;                           /* the step / DETUNE / MIX the law was computed for: set skips */
    uint8_t key_det, key_mix, key_ok;           /* the work when none of them moved (key_ok 0: never computed) */
} mv_ssaw_t;

void mv_ssaw_key(mv_ssaw_t *s);                 /* key down: seven random phases */
/* per block: the centre step (mv_pitch_inc) and the DETUNE / MIX bytes */
void mv_ssaw_set(mv_ssaw_t *s, uint32_t inc, uint32_t detune, uint32_t mix);
void mv_ssaw_render(mv_ssaw_t *s, int32_t *out, uint32_t n);   /* writes n frames, Q15 (up to +-3 x) */

/* ---- HYPERSAW (OSC1 wave 10, JT-80x0's own; Kris 11 Dec 2026): the Virus TI's HyperSaw, measured on OsTIrus (the TI's
 * own DSP code) by black-box renders; our own write-up (claude/jt80x0-hypersaw-stage1-results-2026-12-11.md, tables
 * firmware/gen/mv_hsaw.h by tools/gen_hsaw.py).
 *   up to nine saws, equally spaced in cents (a ratio: the same cents on every note), step by SPREAD (0.034 ct a step
 *   to 32, then x1.785 every 16: 3.50 ct at 64, 34.4 ct at 127, the outer saws +-137 ct);
 *   DENSITY (raw 0..127) is continuous: whole counts at 0, 32, 64, 80, 96, 104, 112, 120, 127 (1..9 saws); the
 *   stack's width and level follow the measured table, the next saw fading in at the top between whole counts;
 *   each full saw 1/sqrt(N); mono; no high-pass; random phases on every key (the TI never resets them);
 *   HyperSub: a square per saw at half its frequency, equal-power crossfaded with the saws (SUB 0..127; the FM-1
 *   build has no knob for it yet: 0).
 * Band limiting: a 4-point BLEP (cubic B-spline) at every wrap, so the output is 2 frames late (a 3-frame carry).
 * SPREAD = CTRL1, DENSITY = CTRL2. Output Q15, up to +-3 x full scale (nine saws in phase).
 * Cost a frame: per sounding saw one add, one compare and a sum (the sub's square only when SUB > 0); per wrap
 * one 64-bit multiply and four taps. Per block: one division when the pitch moves. */
#define MV_HSAW_N 9u
typedef struct {
    uint32_t ph[MV_HSAW_N], inc[MV_HSAW_N];     /* phases and steps, Q32 */
    uint32_t rinc[MV_HSAW_N];                   /* 2^48 / inc: the fraction of a frame since a wrap, Q16 = ph x rinc >> 32 */
    uint32_t r[MV_HSAW_N], rr[MV_HSAW_N];       /* each saw's ratio to the note and its inverse, Q30 */
    int32_t tail[4][3];                         /* the four raw sums' last 3 frames (BLEP taps and frames), carried */
    int32_t g, gn;                              /* a full saw's gain / the fading top saw's, Q15 */
    int32_t gs, gb;                             /* saw / sub share of each, Q15 (equal power) */
    uint32_t sub;                               /* each saw's sub square: bit i set = +1 */
    uint32_t rng;                               /* xorshift32 for the key phases */
    uint32_t key_inc;                           /* the step / SPREAD / DENSITY / SUB the cache was made for */
    uint8_t key_s, key_d, key_v, key_ok;        /* (key_ok 0: never computed) */
    uint8_t n;                                  /* saws sounding: full ones, plus the top one when gn > 0 */
} mv_hsaw_t;

void mv_hsaw_init(mv_hsaw_t *h, uint32_t seed); /* cleared: no saws until the first set; seed: its phase sequence */
void mv_hsaw_key(mv_hsaw_t *h);                 /* key down: new random phases (and sub squares) */
/* per block: the note's step (mv_pitch_inc) and the SPREAD / DENSITY / SUB bytes (0..127) */
void mv_hsaw_set(mv_hsaw_t *h, uint32_t inc, uint32_t spread, uint32_t density, uint32_t sub);
void mv_hsaw_render(mv_hsaw_t *h, int32_t *out, uint32_t n);   /* writes n frames, Q15 (any n) */
#define MV_HSAW_MAXN 16u                        /* frames a pass: its sums live on the stack, and CPU1's is 2 KiB
                                                   (Kris 11 Dec: 64 overran it, CPU1 retired, 8 voices) */
/* the saws' layout for the screens and the tests: saw i's offset from the note in cents (Q16) and gain (Q15) */
uint32_t mv_hsaw_layout(uint32_t spread, uint32_t density, int32_t *cents_q16, int32_t *gain_q15);

/* ---- Feedback oscillator (OSC1 wave 3, "JFBK"): the JP-8000's own feedback delay loop, as the JT-8000's
 * JpFeedbackOsc (project docs osc-shapes/jfbk-A1-algorithm-2026-12-07.md, jfbk-A4-exact-2026-12-08.md). Our own
 * description of the algorithm; no ROM data.
 *
 *   x  = saw in [-1, 1);  P = one period
 *   t1 = line[P];  t2 = line[P (0.5 + H / 254)]        (linear, 7-bit fraction, the JP's weights: sum 127/128)
 *   s  = sat(70/128 x + 40/128 sat(2 t1) + g sat(2 t2)),  g = 51/64 (1 - (1 - FB / 127)^2)
 *   u  = sat((1 - 1/512) s + I);  I -= u / 256         (the in-loop DC servo: this IS the JP's high-pass)
 *   w  = 42/64 u -> the line
 *
 * HYBRID (Kris 8 Dec 2026). Whether a held note settles or keeps phasing depends on the exact arithmetic, so a note
 * whose period fits the line runs the EXACT loop: the JP's own 24-bit integer arithmetic (every shift rounding down,
 * the period / HARMONICS / FEEDBACK glides inside the loop), at the JP's 88.2 kHz, two loop samples per frame and a
 * half-band down to 44.1 kHz. It is bit-for-bit the JT-8000's loop (tools/compare/cmp_jfbk.cpp). It free-runs across
 * notes, as the JP. Lower notes (period > LEN - 2 loop samples: 86 Hz at LEN 1024) run the 44.1 kHz loop below, which
 * keeps the bass range in the same RAM; it starts each note clean. The loop is chosen per note, at the first set after
 * a key (a mode change clears the line: the two loops store it differently).
 *
 * HARMONICS = CTRL1, FEEDBACK = CTRL2, both glided (no zipper). Output Q15; FEEDBACK 0 keeps the old JFBK's level.
 * Storage: the caller's, MV_JFBK_LEN int16 per oscillator (mv_build.h), given to mv_jfbk_init.
 * Cost per frame, exact loop: 2 loop steps (each 2 interpolated reads, 1 write, ~14 multiply-adds, 5 clips, 3 glide
 * steps) + a 9-multiply half-band; the 44.1 kHz loop: one step. No divides per frame. */
typedef struct {
    int16_t *line;                              /* MV_JFBK_LEN words (the caller's): codes (exact) or Q15 (44.1 kHz) */
    uint8_t mode;                               /* 1: the exact 88.2 kHz loop, 0: the 44.1 kHz loop */
    uint8_t keyed;                              /* 1: a new note: choose the loop at the next set */
    uint8_t snap;                               /* 44.1 kHz loop: 1 = the first set takes the knobs at once */
    uint8_t clear;                              /* 44.1 kHz loop: 1 = a new note: line and servo cleared at the next set */
    /* the exact loop (Q23 words; the JP's) */
    int32_t xper, xh, xg;                       /* glides: period (1/512 loop sample), HARMONICS, FEEDBACK */
    int32_t xperT, xhT, xgT;                    /* their targets */
    int32_t xx, xinc;                           /* the saw (24-bit wrap) and its step per loop sample */
    int32_t xI;                                 /* the servo */
    uint32_t xpos;                              /* line position (counts down, as the JP) */
    int32_t hist[32];                           /* loop output for the half-band */
    uint32_t hn;                                /* loop samples made (wraps) */
    /* the 44.1 kHz loop */
    uint32_t wr;                                /* next write index */
    uint32_t ph, inc;                           /* saw phase and step per frame, Q32 */
    uint32_t period, key_inc;                   /* P in samples, Q12, and the step it was made for */
    int32_t h, g;                               /* tap 2's position - 1/2, and its gain: glided, Q30 */
    int32_t ht, gt;                             /* where they glide to, Q30 */
    int32_t servo;                              /* I, Q27 */
} mv_jfbk_t;

void mv_jfbk_init(mv_jfbk_t *f, int16_t *line);
void mv_jfbk_key(mv_jfbk_t *f, uint32_t ph0);  /* a new note (the loop is chosen at the next set) */
void mv_jfbk_set(mv_jfbk_t *f, uint32_t inc, uint32_t harmonics, uint32_t feedback);   /* per block, before render */
void mv_jfbk_render(mv_jfbk_t *f, int32_t *out, uint32_t n);   /* writes n frames, Q15 */
