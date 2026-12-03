/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's extra filter types: see mv_fltx.h. FLOAT: on the FM-1 this file alone is built with the FPU's flags
 * (tools/build.py); on a computer mv_voice.c includes it. Nothing here is called unless a patch picks type 3 or 4. */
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
        float s1, s2, s3, s4, G, k, cx, c1, c2, c3, c4, og;
        uint32_t rng;
        const int y2tap = slope == 0u;          /* SLOPE -12: the 2nd pole (the JT's Moog LP2) */
        mg_coef(x, note_q8, reso);
        s1 = x->u.mg.s[0]; s2 = x->u.mg.s[1]; s3 = x->u.mg.s[2]; s4 = x->u.mg.s[3];
        G = x->u.mg.G; k = x->u.mg.k; og = x->u.mg.outg;
        cx = x->u.mg.cx; c1 = x->u.mg.c1; c2 = x->u.mg.c2; c3 = x->u.mg.c3; c4 = x->u.mg.c4;
        rng = x->u.mg.rng;
        for (i = 0; i < n; i++) {
            float in, u, v, y1, y2, y3, y4, y;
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
}
