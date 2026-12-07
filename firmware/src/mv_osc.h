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
    uint32_t pw;                                /* SQR: width as a phase, Q32 */
    int32_t dc;                                 /* SQR: the width's DC (Q15), subtracted */
    int32_t saw_c;                              /* JvSAW: beta * 4pi^2/3 * G, Q16 */
    int32_t tri_g;                              /* Tri-mod: gain g, Q16 */
    uint32_t tri_p[4];                          /* Tri-mod: the four wrap phases, Q32 */
    const int16_t *ta, *tb;                     /* JvTRI: this level of the two frames around SHAPE */
    int32_t tm;                                 /* JvTRI: position between them, Q14 */
    uint32_t tlog2;                             /* JvTRI: log2 of the level's length */
    uint8_t wtb;                                /* WT: the bank (the patch's TABLE, 0 = the first), set by the voice
                                                   before mv_osc_shape */
} mv_osc_t;

enum { MV_W_SQR, MV_W_SAW, MV_W_TRIMOD, MV_W_JVTRI, MV_W_SINE, MV_W_WT };   /* the waves mv_osc_render draws. JT-80x0's
                                                   own (Kris 2 Dec): SINE (the JT's Wave::Sine: no shape, CTRL1 /
                                                   CTRL2 unused); WT, a wavetable bank (mv_osc_t.wtb, firmware/gen/
                                                   mv_wt.h): CTRL1 SCANs its waves, crossfading neighbours, read as
                                                   JvTRI is (level by pitch, linear in the cycle and between waves) */

/* shape for a wave from its CTRL1 byte (0..127) plus a signed modulation in Q15 of the knob's range
 * (LFO1 via CTRL2: 0 = none). Control rate; for JvTRI after inc is set (the mip level follows the pitch). */
void mv_osc_shape(mv_osc_t *o, uint32_t wave, uint32_t ctrl1, int32_t mod_q15);
void mv_osc_render(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n);
/* the screens' picture of a WT bank (mv_kui.c): its wave at SCAN ctrl1 (0..127), phase ph16 (0..65535), Q14 (+-16384) */
int32_t mv_wt_draw(uint32_t bank, uint32_t ctrl1, uint32_t ph16);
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

/* ---- Feedback oscillator (OSC1 wave 3, "JFBK"): the JP-8000's own feedback delay loop, as the JT-8000's
 * JpFeedbackOsc (route A, 2026-12-07; project doc osc-shapes/jfbk-A1-algorithm-2026-12-07.md), in fixed point and
 * compared with it (tools/compare/cmp_jfbk.cpp). Our own description of the algorithm; no ROM data.
 *
 *   x  = saw in [-1, 1);  P = one period in samples (fs / f0)
 *   t1 = line[P];  t2 = line[P (0.5 + H / 254)]        (linear, 7-bit fraction, the JP's weights: sum 127/128)
 *   s  = sat(70/128 x + 40/128 sat(2 t1) + g sat(2 t2)),  g = 51/64 (1 - (1 - FB / 127)^2)
 *   u  = sat((1 - 1/512) s + I);  I -= kI u            (the in-loop DC servo: this IS the JP's high-pass)
 *   w  = 42/64 u -> the line;  out = w x 1.3077        (FEEDBACK 0 keeps the level the old JFBK had)
 *
 * HARMONICS = CTRL1, FEEDBACK = CTRL2. H / 254 and g glide to the knobs per frame (one pole, 23 ms): no zipper.
 * Signals Q20, coefficients Q30, the line int16 Q15, the servo Q27. P is set once a block (mv_jfbk_set).
 * Storage: the caller's, MV_JFBK_LEN int16 per oscillator (mv_build.h), given to mv_jfbk_init.
 * Cost per frame: 2 interpolated reads, 1 write, 2 glide steps, the servo; no tables, no divides. */
typedef struct {
    int16_t *line;                              /* MV_JFBK_LEN samples, Q15 (the caller's) */
    uint32_t wr;                                /* next write index */
    uint32_t ph, inc;                           /* saw phase and step per frame, Q32 */
    uint32_t period, key_inc;                   /* P in samples, Q12, and the step it was made for */
    int32_t h, g;                               /* tap 2's position - 1/2, and its gain: glided, Q30 */
    int32_t ht, gt;                             /* where they glide to, Q30 */
    int32_t servo;                              /* I, Q27 */
    uint8_t snap;                               /* 1: the first set takes the knobs at once (no glide up from 0) */
    uint8_t clear;                              /* 1: a new note: the line and servo are cleared at the next set */
} mv_jfbk_t;

void mv_jfbk_init(mv_jfbk_t *f, int16_t *line);
void mv_jfbk_key(mv_jfbk_t *f, uint32_t ph0);  /* key down from silence: saw at ph0, loop memory cleared (the glides run on) */
void mv_jfbk_set(mv_jfbk_t *f, uint32_t inc, uint32_t harmonics, uint32_t feedback);   /* per block, before render */
void mv_jfbk_render(mv_jfbk_t *f, int32_t *out, uint32_t n);   /* writes n frames, Q15 */
