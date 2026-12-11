/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's extra filter types: see mv_fltx.h. FLOAT: on the FM-1 this file alone is built with the FPU's flags
 * (tools/build.py); on a computer mv_voice.c includes it. Nothing here is called unless a patch picks type 3..6. */
#include "mv_fltx.h"

/* ---- SH-101 (type 3): sh101_vcf.h, settings as M-Vsynth2's type 5 (its README "Build settings"; Kris 17 Nov) */
#ifndef SH101_RES_TAPER
#define SH101_RES_TAPER 2.0f        /* the RES knob sings from ~108 of 127 (the 101's linear slider: 92), more of the
                                       knob below the onset; the full 101 range still at 127 */
#endif
#ifndef SH101_SING_TRIM
#define SH101_SING_TRIM 0.7f        /* singing eased to -3 dB at full RES (the circuit sings +5.6 dB over a full
                                       oscillator: right for a mono synth, hot for 12 voices) */
#endif
#include "sh101_vcf.h"              /* (44.1 kHz: OBV_SH101_FS; mv_build.h keeps MV_FLT_X off at other rates) */

/* ---- MOOG (type 4): the JT-8000's MoogLinear4 (src/core/dsp/VAFilterCore.h, Kris's, MIT) as its FilterSection plays
 * VA type 5 (LP4) / 6 (LP2): the closed-form ZDF solve of the 4-pole ladder (Zavalishin), the feedback through the
 * bounded saturator moog_sat (Vs 2: va_sat(x / 2) x 2), k = 4.10 x (RESO / 127)^0.30 (past the k = 4 onset: it sings),
 * the input staged x 0.845 and the output x (1 / 0.845)(1 + 0.7 k) (the POST resonance make-up), a 1e-7 dither so it
 * can start singing from silence, then tanh (the JT's output stage) to +-1. SLOPE -24: the 4th pole's output, -12: the
 * 2nd's (the feedback is the 4th's either way). Cutoff 5 Hz .. 0.45 fs, as the JT's.
 * Not as the JT: va_sat's 1 / sqrt by two Newton steps (to ~1e-5) and tanh from exp2 (to ~1e-6): no libm here; per
 * block, the solve's constants (the JT: per frame) */
#define MG_RES_MAX   4.10f                      /* FilterSection::mapResonance, types 5..7 */
#define MG_GAMMA     0.30f                      /* kShape row 5: the resonance knob's lift */
#define MG_IN        0.845f                     /* kShape row 5: input staging */
#define MG_COMP      0.7f                       /* JT_OPT_FILTER_RES_COMP x resComp 1 */
#define MG_DITHER    1.0e-7f

/* ---- DIODE (type 5) and MS-20 (type 6): Kris 11 Dec 2026, claude/jt80x0-diode-ms20-filters-proposal-2026-12-11.md.
 * Written here from the circuits' equations (Zavalishin, "The Art of VA Filter Design"), after the ANALOG 2 filter
 * models of w0ts/optimist (firmware/src/engines/analog/a2_models.c, a2m_diod and a2m_ms20, GPL-3.0-only): their
 * structure and constants, not their code (decision 5a). Credit: w0ts, optimist.
 *   DIODE  four equal one-pole stages, each loading the one before: y' = wc (A y + e1 u), A tridiagonal (rows
 *          -2 1 / 1 -2 1 / 1 -2 1 / 1 -1). Its polynomial s^4 + 7 s^3 + 15 s^2 + 10 s + 1 rings at sqrt(10 / 7) wc when
 *          k = 18.4, so g / 1.195 makes it ring at the cutoff. Trapezoidal: (I - g A) y = s + g e1 u, tridiagonal,
 *          solved each frame by the Thomas algorithm (its reciprocal pivots w worked out at each block's end: no
 *          matrix, no divide in the loop; Kris 22:44 saw 96 % CPU at 12 voices with a 4 x 4 inverse a block and P s a
 *          frame), y = S + q u with q = (I - g A)^-1 g e1, the states s <- 2 y - s. The feedback k
 *          from the 4th stage, solved linearly, then a tanh at the ladder's input: u = tanh((x cin - k S4) / (1 + k q4)).
 *          The input made up by cin = 1 + k / 2 (the bass the feedback takes: the passband falls ~5 dB, evenly, at high
 *          RES), the output by outg = 1 + k / 11 (the ringing). A 150 Hz high-pass in the loop (the 303's) was tried and
 *          dropped (Kris 11 Dec): even at 50 Hz it stopped the ringing below ~500 Hz and pulled it 25..160 cents sharp
 *          above. SLOPE -24: the 4th stage, -12: the 2nd. k = 22 x RESO / 127: rings from RESO ~106.
 *   MS-20  Sallen-Key 2-pole: y1' = wc (x - y1 + f), y2' = wc (y1 - y2), f = k tanh(y1 - y2) (its band fed back;
 *          1 / (s^2 + (2 - k) s + 1) while linear: rings at the cutoff from k = 2, the tanh sets the scream). The band
 *          solved linearly for the tanh's argument, then the stages with f. SLOPE -12: its low-pass; -24: one more
 *          one-pole after it, 18 dB (the UI shows -18). k = 2.3 x RESO / 127: rings from RESO ~110.
 * Both run half scale into their nonlinearity (x 0.5 in, x 2 out): a full-scale oscillator grits a little, as on
 * optimist. Output to +-8 x as SH-101's (the voice's tail follows). */
#define DD_GSC     0.83666003f                  /* 1 / sqrt(10 / 7): the ladder rings at 1.195 wc */
#ifndef DD_K_MAX
#define DD_K_MAX   22.0f
#endif
#define DD_CIN     DD_CIN_K                     /* (trims: set by the level checks, tests/mv_fltx_test.c) */
#define DD_HALF    0.5f
#define DD_NC      16u                          /* g w1..w4 gw1..gw3 q1..q4 inv (ramped: 0..12), k cin outg */
#define DD_NR      13u
#define MS_K_MAX   2.3f
#define MS_HALF    0.5f
#define MS_NC      4u                           /* G, h = 1 / (1 + g), dn, k */
#ifndef DD_CIN_K
#define DD_CIN_K   0.5f                         /* input make-up per unit of k (optimist's 1 + k / 2) */
#endif
#ifndef DD_OUT_K
#define DD_OUT_K   0.0909f                      /* output make-up per unit of k (1 / 11) */
#endif
#ifndef DD_TRIM
#define DD_TRIM    1.0f                         /* level against the JP's LPF -24 */
#endif
#ifndef MS_TRIM
#define MS_TRIM    1.0f
#endif
#define MG_NC      8u                           /* MOOG's ramped constants: cx c1 c2 c3 c4 G k outg */

#define Q15_IN  (1.0f / 32768.0f)                /* Q15 -> 1.0 = a full-scale oscillator */
#define Q15_OUT 32768.0f
#define OUT_MAX 262144.0f                        /* +-8 x full scale: the JP filter's own knee (mv_filter.h) */

typedef struct {
    uint32_t type;                              /* the type the state belongs to (0: none yet): a change starts clean */
    uint32_t seed;                              /* the voice's noise seed (mv_fltx_reset) */
    union {
        struct { sh101_coef_t c; sh101_state_t s; } sh;
        struct {
            float cx, c1, c2, c3, c4;           /* y4 = cx x + c1 s1 + c2 s2 + c3 s3 + c4 s4 (the ZDF solve) */
            float G, k, outg;                   /* stage gain g / (1 + g), loop gain, output make-up */
            float s[4];                         /* the stages' TPT states */
            int32_t note, reso;                 /* what the constants were made for (valid 0: none) */
            uint32_t valid, rng;                /* rng: the dither (the JT's LCG) */
        } mg;
        struct {                                /* DIODE */
            float c[DD_NC];                     /* this block's end (dd_coef) */
            float s[4];                         /* the stages' TPT states */
            int32_t note, reso;
            uint32_t valid;
        } dd;
        struct {                                /* MS-20 */
            float c[MS_NC];
            float s1, s2, s4;                   /* the two stages', the -18's extra pole */
            int32_t note, reso;
            uint32_t valid;
        } ms;
    } u;
} fx_t;
_Static_assert(sizeof(fx_t) <= sizeof(mv_fltx_t), "mv_fltx_t: MV_FLTX_WORDS too small");

static int32_t sh_lo, sh_hi;                    /* the SH-101's FREQ range as MIDI notes, Q8 (7 Hz .. 11.55 kHz) */
static int32_t mg_lo;                           /* the MOOG's floor, 5 Hz, as a MIDI note (Q8); its top: 0.45 fs, in
                                                   sh101_g_q8 */
static float mg_k[128];                         /* MOOG loop gain per RESO byte */

/* 1 / sqrt(a), a >= 1: the bit estimate and two Newton steps (relative error ~5e-6) */
static inline float rsqrt2(float a)
{
    union { float f; uint32_t i; } u = { a };
    float y;
    u.i = 0x5F3759DFu - (u.i >> 1);
    y = u.f;
    y = y * (1.5f - 0.5f * a * y * y);
    return y * (1.5f - 0.5f * a * y * y);
}
/* the ladder's feedback saturator, moog_sat: va_sat(x / 2) x 2 = x / sqrt(1 + x^2 / 4) */
static inline float mg_sat(float x) { return x * rsqrt2(1.0f + 0.25f * x * x); }
/* tanh(y) = (e - 1) / (e + 1), e = 2^(2 y log2 e); held at +-1 past |y| = 9 (where tanh is 1 to float precision) */
static inline float mg_tanh(float y)
{
    float e;
    if (y > 9.0f) return 1.0f;
    if (y < -9.0f) return -1.0f;
    e = sh101_exp2f(y * 2.885390082f);
    return (e - 1.0f) / (e + 1.0f);
}

void mv_fltx_init(void)
{
    sh101_init();
    sh_lo = (int32_t)((69.0f + 12.0f * sh101_log2f(SH101_CUT_MIN_HZ / 440.0f)) * 256.0f);
    sh_hi = (int32_t)((69.0f + 12.0f * sh101_log2f(SH101_CUT_MAX_HZ / 440.0f)) * 256.0f);
    {
        int32_t r;
        mg_lo = (int32_t)((69.0f + 12.0f * sh101_log2f(5.0f / 440.0f)) * 256.0f);
        mg_k[0] = 0.0f;
        for (r = 1; r < 128; r++)               /* 4.10 x (r / 127)^0.30 */
            mg_k[r] = MG_RES_MAX * sh101_exp2f(MG_GAMMA * sh101_log2f((float)r / 127.0f));
    }
}

void mv_fltx_reset(mv_fltx_t *f, uint32_t seed)
{
    fx_t *x = (fx_t *)(void *)f;
    x->type = 0;                                /* the next render starts the type it is given from silence */
    x->seed = seed | 1u;
}

static void start(fx_t *x, uint32_t type)
{
    x->type = type;
    if (type == MV_FLTX_SH101) { x->u.sh.c.valid = 0; sh101_reset(&x->u.sh.s, x->seed); }
    if (type == MV_FLTX_MOOG) {
        x->u.mg.valid = 0; x->u.mg.rng = x->seed;
        x->u.mg.s[0] = x->u.mg.s[1] = x->u.mg.s[2] = x->u.mg.s[3] = 0.0f;
    }
    if (type == MV_FLTX_DIODE) {
        x->u.dd.valid = 0;
        x->u.dd.s[0] = x->u.dd.s[1] = x->u.dd.s[2] = x->u.dd.s[3] = 0.0f;
    }
    if (type == MV_FLTX_MS20) { x->u.ms.valid = 0; x->u.ms.s1 = x->u.ms.s2 = x->u.ms.s4 = 0.0f; }
}

/* a state gone wild (NaN fails both tests, or past 1e4): the filter from silence (Kris 11 Dec, the guard) */
static inline int wild(float v) { return !(v < 1.0e4f && v > -1.0e4f); }

/* the ramp: d[j] = (nw[j] - c[j]) / n, so c + d before each frame ends the block on nw */
static void ramp_d(float *d, const float *c, const float *nw, uint32_t nc, uint32_t n)
{
    const float r = 1.0f / (float)n;
    uint32_t j;
    for (j = 0; j < nc; j++) d[j] = (nw[j] - c[j]) * r;
}

/* the MOOG's constants for a cutoff (MIDI note, Q8) and RESO byte: once a block when either moved */
static void mg_coef(fx_t *x, int32_t note_q8, uint32_t reso)
{
    float g, G, inv, G2, G4, d, k;
    if (note_q8 < mg_lo) note_q8 = mg_lo;
    if (reso > 127u) reso = 127u;
    if (x->u.mg.valid && x->u.mg.note == note_q8 && x->u.mg.reso == (int32_t)reso) return;
    x->u.mg.valid = 1; x->u.mg.note = note_q8; x->u.mg.reso = (int32_t)reso;
    g = sh101_g_q8(note_q8);                    /* tan(pi f / fs), f held to 0.45 fs */
    k = mg_k[reso];
    G = g / (1.0f + g);
    inv = 1.0f / (1.0f + g);
    G2 = G * G; G4 = G2 * G2;
    d = 1.0f / (1.0f + k * G4);                 /* y4 (1 + k G^4) = G^4 x + G^3 s1/(1+g) + G^2 s2/(1+g) + G s3/(1+g) + s4/(1+g) */
    x->u.mg.cx = G4 * d;
    x->u.mg.c1 = G2 * G * inv * d;
    x->u.mg.c2 = G2 * inv * d;
    x->u.mg.c3 = G * inv * d;
    x->u.mg.c4 = inv * d;
    x->u.mg.G = G; x->u.mg.k = k;
    x->u.mg.outg = (1.0f / MG_IN) * (1.0f + MG_COMP * k);
}

static void mg_get(const fx_t *x, float *o)
{
    o[0] = x->u.mg.cx; o[1] = x->u.mg.c1; o[2] = x->u.mg.c2; o[3] = x->u.mg.c3; o[4] = x->u.mg.c4;
    o[5] = x->u.mg.G; o[6] = x->u.mg.k; o[7] = x->u.mg.outg;
}

/* the MOOG over a block from the constants c0, stepped by d each frame (d 0: still; inlined both ways, so the still
 * loop is the one of before 11 Dec) */
static inline __attribute__((always_inline)) void mg_loop(fx_t *x, const float *c0, const float *d, const int y2tap,
                                                          int32_t *buf, uint32_t n)
{
    float s1, s2, s3, s4, G = c0[5], k = c0[6], cx = c0[0], c1 = c0[1], c2 = c0[2], c3 = c0[3], c4 = c0[4], og = c0[7];
    uint32_t rng, i;
    s1 = x->u.mg.s[0]; s2 = x->u.mg.s[1]; s3 = x->u.mg.s[2]; s4 = x->u.mg.s[3];
    rng = x->u.mg.rng;
    for (i = 0; i < n; i++) {
        float in, u, v, y1, y2, y3, y4, y;
        if (d) { cx += d[0]; c1 += d[1]; c2 += d[2]; c3 += d[3]; c4 += d[4]; G += d[5]; k += d[6]; og += d[7]; }
        rng = rng * 1664525u + 1013904223u;
        in = ((float)buf[i] * Q15_IN + MG_DITHER * (float)(int32_t)rng * (1.0f / 2147483648.0f)) * MG_IN;
        u = in - k * mg_sat(cx * in + c1 * s1 + c2 * s2 + c3 * s3 + c4 * s4);   /* the solved y4, bounded */
        v = (u - s1) * G;  y1 = v + s1;  s1 = y1 + v;
        v = (y1 - s2) * G; y2 = v + s2;  s2 = y2 + v;
        v = (y2 - s3) * G; y3 = v + s3;  s3 = y3 + v;
        v = (y3 - s4) * G; y4 = v + s4;  s4 = y4 + v;
        y = mg_tanh((y2tap ? y2 : y4) * og);
        buf[i] = (int32_t)(y * Q15_OUT);
    }
    x->u.mg.s[0] = s1; x->u.mg.s[1] = s2; x->u.mg.s[2] = s3; x->u.mg.s[3] = s4;
    x->u.mg.rng = rng;
}

/* float -> the buffer, held to +-8 x full scale */
static inline int32_t to_q15(float y)
{
    y *= Q15_OUT;
    if (y > OUT_MAX) y = OUT_MAX;
    if (y < -OUT_MAX) y = -OUT_MAX;
    return (int32_t)y;
}

/* DIODE's constants for a cutoff (MIDI note, Q8; floor 5 Hz) and RESO. M = I - g A is tridiagonal: diagonal 1 + 2 g
 * (the last 1 + g), off-diagonals -g; Thomas: w1 = 1 / (1 + 2 g), wi = 1 / (bi - g^2 w(i-1)). q = M^-1 (g e1) */
static void dd_coef(float *c, int32_t note_q8, uint32_t reso)
{
    const float g = sh101_g_q8(note_q8) * DD_GSC, k = (float)reso * (DD_K_MAX / 127.0f), g2 = g * g;
    float w1, w2, w3, w4, e1, e2, e3, q4, q3, q2;
    w1 = 1.0f / (1.0f + 2.0f * g);
    w2 = 1.0f / (1.0f + 2.0f * g - g2 * w1);
    w3 = 1.0f / (1.0f + 2.0f * g - g2 * w2);
    w4 = 1.0f / (1.0f + g - g2 * w3);
    e1 = g * w1; e2 = g * e1 * w2; e3 = g * e2 * w3; q4 = g * e3 * w4;   /* the solve with d = g e1 */
    q3 = e3 + g * w3 * q4; q2 = e2 + g * w2 * q3;
    c[0] = g; c[1] = w1; c[2] = w2; c[3] = w3; c[4] = w4;
    c[5] = g * w1; c[6] = g * w2; c[7] = g * w3;
    c[8] = e1 + g * w1 * q2; c[9] = q2; c[10] = q3; c[11] = q4;
    c[12] = 1.0f / (1.0f + k * q4);             /* the linear solve's 1 / (1 + k q4) */
    c[13] = k;
    c[14] = DD_HALF * (1.0f + DD_CIN * k);      /* input: half scale, made up as RES rises */
    c[15] = DD_TRIM * (1.0f + DD_OUT_K * k) / DD_HALF;
}

/* the DIODE over a block from the constants c0, stepped by d each frame (d 0: still). All in scalars: forward
 * e = (s + g e(i-1)) w, back S = e + g w S(i+1) (10 operations), then y = S + q u */
static inline __attribute__((always_inline)) void dd_loop(fx_t *x, const float *c0, const float *d, const int y2tap,
                                                          int32_t *buf, uint32_t n)
{
    float g = c0[0], w1 = c0[1], w2 = c0[2], w3 = c0[3], w4 = c0[4], gw1 = c0[5], gw2 = c0[6], gw3 = c0[7];
    float q1 = c0[8], q2 = c0[9], q3 = c0[10], q4 = c0[11], inv = c0[12];
    const float k = c0[13], cin = c0[14] * Q15_IN, og = c0[15];
    float s1 = x->u.dd.s[0], s2 = x->u.dd.s[1], s3 = x->u.dd.s[2], s4 = x->u.dd.s[3];
    uint32_t i;
    for (i = 0; i < n; i++) {
        float e1, e2, e3, S1, S2, S3, S4, u, y1, y2, y3, y4;
        if (d) {
            g += d[0]; w1 += d[1]; w2 += d[2]; w3 += d[3]; w4 += d[4]; gw1 += d[5]; gw2 += d[6]; gw3 += d[7];
            q1 += d[8]; q2 += d[9]; q3 += d[10]; q4 += d[11]; inv += d[12];
        }
        e1 = s1 * w1;
        e2 = (s2 + g * e1) * w2;
        e3 = (s3 + g * e2) * w3;
        S4 = (s4 + g * e3) * w4;
        S3 = e3 + gw3 * S4;
        S2 = e2 + gw2 * S3;
        S1 = e1 + gw1 * S2;
        u = mg_tanh(((float)buf[i] * cin - k * S4) * inv);
        y1 = S1 + q1 * u; y2 = S2 + q2 * u; y3 = S3 + q3 * u; y4 = S4 + q4 * u;
        s1 = 2.0f * y1 - s1; s2 = 2.0f * y2 - s2; s3 = 2.0f * y3 - s3; s4 = 2.0f * y4 - s4;
        buf[i] = to_q15((y2tap ? y2 : y4) * og);
    }
    x->u.dd.s[0] = s1; x->u.dd.s[1] = s2; x->u.dd.s[2] = s3; x->u.dd.s[3] = s4;
}

static void dd_render(fx_t *x, uint32_t slope, uint32_t reso, int32_t note_q8, int32_t *buf, uint32_t n)
{
    float nw[DD_NC], d[DD_NC], o[DD_NC];
    uint32_t j;
    if (note_q8 < mg_lo) note_q8 = mg_lo;
    if (reso > 127u) reso = 127u;
    if (wild(x->u.dd.s[0]) || wild(x->u.dd.s[1]) || wild(x->u.dd.s[2]) || wild(x->u.dd.s[3]))
        x->u.dd.s[0] = x->u.dd.s[1] = x->u.dd.s[2] = x->u.dd.s[3] = 0.0f;
    if (x->u.dd.valid && x->u.dd.note == note_q8 && x->u.dd.reso == (int32_t)reso) {
        dd_loop(x, x->u.dd.c, 0, slope == 0u, buf, n);
        return;
    }
    dd_coef(nw, note_q8, reso);
    for (j = 0; j < DD_NC; j++) o[j] = x->u.dd.c[j];
    if (x->u.dd.valid) {
        o[13] = nw[13]; o[14] = nw[14]; o[15] = nw[15];   /* (k, cin, outg: RESO only, taken at once) */
        ramp_d(d, o, nw, DD_NR, n);
        dd_loop(x, o, d, slope == 0u, buf, n);
    } else {
        dd_loop(x, nw, 0, slope == 0u, buf, n);
    }
    for (j = 0; j < DD_NC; j++) x->u.dd.c[j] = nw[j];
    x->u.dd.valid = 1; x->u.dd.note = note_q8; x->u.dd.reso = (int32_t)reso;
}

/* MS-20's constants: G = g / (1 + g), h = 1 / (1 + g), dn = 1 / (1 - k G (1 - G)) (k <= 2.3: dn <= 2.4), k */
static void ms_coef(float *c, int32_t note_q8, uint32_t reso)
{
    const float g = sh101_g_q8(note_q8), k = (float)reso * (MS_K_MAX / 127.0f), G = g / (1.0f + g);
    c[0] = G; c[1] = 1.0f / (1.0f + g); c[2] = 1.0f / (1.0f - k * G * (1.0f - G)); c[3] = k;
}

static inline __attribute__((always_inline)) void ms_loop(fx_t *x, const float *c0, const float *d, const int p18,
                                                          int32_t *buf, uint32_t n)
{
    float G = c0[0], h = c0[1], dn = c0[2], k = c0[3], s1 = x->u.ms.s1, s2 = x->u.ms.s2, s4 = x->u.ms.s4;
    uint32_t i;
    for (i = 0; i < n; i++) {
        float in, y1, y2, f, y;
        if (d) { G += d[0]; h += d[1]; dn += d[2]; k += d[3]; }
        in = (float)buf[i] * (Q15_IN * MS_HALF);
        y1 = (G * in + (s1 - G * k * s2) * h) * dn;   /* the band, linear: the tanh's argument */
        f = k * mg_tanh((1.0f - G) * y1 - s2 * h);
        y1 = G * (in + f) + s1 * h;
        y2 = G * y1 + s2 * h;
        s1 = 2.0f * y1 - s1; s2 = 2.0f * y2 - s2;
        if (p18) {                              /* -18: one more pole */
            const float v = (y2 - s4) * G;
            y = v + s4; s4 = y + v;
        } else y = y2;
        buf[i] = to_q15(y * (MS_TRIM / MS_HALF));
    }
    x->u.ms.s1 = s1; x->u.ms.s2 = s2; x->u.ms.s4 = s4;
}

static void ms_render(fx_t *x, uint32_t slope, uint32_t reso, int32_t note_q8, int32_t *buf, uint32_t n)
{
    float nw[MS_NC], d[MS_NC], o[MS_NC];
    uint32_t j;
    if (note_q8 < mg_lo) note_q8 = mg_lo;
    if (reso > 127u) reso = 127u;
    if (wild(x->u.ms.s1) || wild(x->u.ms.s2) || wild(x->u.ms.s4)) x->u.ms.s1 = x->u.ms.s2 = x->u.ms.s4 = 0.0f;
    if (x->u.ms.valid && x->u.ms.note == note_q8 && x->u.ms.reso == (int32_t)reso) {
        ms_loop(x, x->u.ms.c, 0, slope != 0u, buf, n);
        return;
    }
    ms_coef(nw, note_q8, reso);
    for (j = 0; j < MS_NC; j++) o[j] = x->u.ms.c[j];
    if (x->u.ms.valid) {
        ramp_d(d, o, nw, MS_NC, n);
        ms_loop(x, o, d, slope != 0u, buf, n);
    } else {
        ms_loop(x, nw, 0, slope != 0u, buf, n);
    }
    for (j = 0; j < MS_NC; j++) x->u.ms.c[j] = nw[j];
    x->u.ms.valid = 1; x->u.ms.note = note_q8; x->u.ms.reso = (int32_t)reso;
}

void mv_fltx_render(mv_fltx_t *f, uint32_t type, uint32_t slope, uint32_t reso, int32_t note_q8, int32_t *buf, uint32_t n)
{
    fx_t *x = (fx_t *)(void *)f;
    uint32_t i;
    if (x->type != type) start(x, type);
    if (type == MV_FLTX_SH101) {
        sh101_coef_t *c = &x->u.sh.c;
        sh101_state_t *s = &x->u.sh.s;
        /* the cutoff where it sings, held to the 101's FREQ range; RES by its knob law (once a block, cached) */
        sh101_coef(c, note_q8 < sh_lo ? sh_lo : note_q8 > sh_hi ? sh_hi : note_q8, sh101_panel_res((int32_t)reso));
        for (i = 0; i < n; i++) {
            float y = sh101_process(c, s, (float)buf[i] * Q15_IN) * Q15_OUT;
            if (y > OUT_MAX) y = OUT_MAX;
            if (y < -OUT_MAX) y = -OUT_MAX;
            buf[i] = (int32_t)y;
        }
    } else if (type == MV_FLTX_MOOG) {
        const int32_t on = x->u.mg.note, orr = x->u.mg.reso;
        const uint32_t had = x->u.mg.valid;
        float o[MG_NC], nw[MG_NC], d[MG_NC];
        mg_get(x, o);                           /* the last block's constants: the ramp starts there */
        mg_coef(x, note_q8, reso);
        if (wild(x->u.mg.s[0]) || wild(x->u.mg.s[1]) || wild(x->u.mg.s[2]) || wild(x->u.mg.s[3]))
            x->u.mg.s[0] = x->u.mg.s[1] = x->u.mg.s[2] = x->u.mg.s[3] = 0.0f;
        mg_get(x, nw);
        if (had && (x->u.mg.note != on || x->u.mg.reso != orr)) {
            ramp_d(d, o, nw, MG_NC, n);
            mg_loop(x, o, d, slope == 0u, buf, n);
        } else {
            mg_loop(x, nw, 0, slope == 0u, buf, n);   /* still: as before 11 Dec, bit for bit */
        }
    } else if (type == MV_FLTX_DIODE) {
        dd_render(x, slope, reso, note_q8, buf, n);
    } else if (type == MV_FLTX_MS20) {
        ms_render(x, slope, reso, note_q8, buf, n);
    }
}
