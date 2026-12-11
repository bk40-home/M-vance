/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance oscillators: see mv_osc.h. Constants carry the JT float value they come from. */
#include "mv_osc.h"
#include "mv_build.h"                            /* MV_TRI_TABLE */
#include "mv_tables.h"                           /* MV_SINE_Q15 */
#if MV_WT
#include "mv_wt.h"                               /* the wavetables (tools/gen_wt.py) */
#endif
#if MV_WT_AUD
/* the audition bank (mv_osc.h): RAM, filled by the editor page. aud_n 0 = off (the hot path pays one test, at
 * control rate, in mv_osc_shape and the screen's picture) */
static int16_t aud_tab[MV_WT_AUD_MAX * MV_WT_SPF];
static uint32_t aud_n;
int16_t *mv_wt_aud_buf(uint32_t *spf, uint32_t *max)
{
    if (spf) *spf = MV_WT_SPF;
    if (max) *max = MV_WT_AUD_MAX;
    return aud_tab;
}
void mv_wt_aud_set(uint32_t n) { aud_n = n >= 2u && n <= MV_WT_AUD_MAX ? n : 0u; }
#endif
#if MV_TRI_TABLE
#include "mv_jvtri.h"                            /* the reduced JvTRI table (60 KB, flash) */
#endif

/* ---- polyBLEP for a jump of height 2 (from +1 to -1 or back), in Q15 of the unit residual.
 * d = phase since the jump (Q32, wrapping): within one frame after it, -(1 - d/inc)^2; within one frame before
 * it (d close to 2^32), +(1 - (2^32 - d)/inc)^2; else 0. The fraction uses one 32-bit division: inc >> 15 is
 * the step in Q17 units, so d / (inc >> 15) is d / inc in Q15. */
static inline int32_t blep(uint32_t d, uint32_t inc, uint32_t incq)
{
    uint32_t x;
    if (d < inc) {
        x = d / incq;
        if (x > 32767u) x = 32767u;
        x = 32768u - x;
        return -(int32_t)((x * x) >> 15);
    }
    d = 0u - d;                                 /* distance to the jump ahead */
    if (d <= inc) {
        x = d / incq;
        if (x > 32767u) x = 32767u;
        x = 32768u - x;
        return (int32_t)((x * x) >> 15);
    }
    return 0;
}

/* Law constants, from OscCore.cpp (JT float value in the comment), in Q16 so the per-block maths keeps
 * ~1e-5 precision: the port then sits 60..90 dB under the float signal (tools/compare/cmp_osc.cpp). */
/* ---- JvSAW: beta(k) = 1.2118 - 4.70 k, k >= 0.0334; G = 0.6034671; B3 scale 4pi^2/3 = 13.1594725 */
#define SAW_G_Q16     39549                     /* 0.6034671 */
#define SAW_KMIN_Q20  35022                     /* 0.0334 (Q20) */
#define SAW_B0_Q16    79417                     /* 1.2118 */
#define SAW_BK_Q16    308019                    /* 4.70 */
#define SAW_SCALE_Q16 520437                    /* 13.1594725 * 0.6034671 (the B3 scale folded with G) */
/* ---- Tri-mod: g = 1.635 - 0.967 (k - 1/2), clamped 1.375 .. 2.02 */
#define TRI_GMID_Q16  107151                    /* 1.635 */
#define TRI_GK_Q16    63373                     /* 0.967 */
#define TRI_GMIN_Q16  90112                     /* 1.375 */
#define TRI_GMAX_Q16  132383                    /* 2.02 */
/* ---- SQR width: 0.5 + 0.5 * 0.944 * k, floor 50 % (JpPwm), cap 95 % (OscCore::setShape) */
#define PW_SPAN_Q31   2027224432u               /* 0.944 * 2^31 */
#define PW_MAX_Q32    4080218931u               /* 0.95 * 2^32 */

/* ==== WT's WARP (mv_osc.h MV_WARP_*; Kris 11 Dec 2026, warp stages 2 and 3) ==== */
/* the constants for o->wm / o->wa (control rate; divisions here, none per frame); returns the warp's steepest slope,
 * Q16 (1 = 65536), for the mip level. OFF, or AMOUNT 0: wme = OFF, 65536 */
static uint32_t warp_setup(mv_osc_t *o)
{
    const uint32_t a = o->wa > 127u ? 127u : o->wa;
    uint32_t m16;
    o->wme = (uint8_t)(o->wm < MV_WARP_N && a ? o->wm : MV_WARP_OFF);
    switch (o->wme) {
    case MV_WARP_SYNC: case MV_WARP_SYNCW: case MV_WARP_SYNCH:
        o->wk = 65536u + a * 15u * 65536u / 127u;           /* the ratio 1 .. 16, Q16 */
        o->wd = a >= 16u ? 32767 : (int32_t)(a * 32767u / 16u);   /* the window's depth: full from AMOUNT 16 */
        return o->wk;
    case MV_WARP_BENDP: case MV_WARP_BENDM: case MV_WARP_BENDPM:
        o->wb = (int32_t)(a * 32767u / 127u);
        if (o->wme == MV_WARP_BENDM) o->wb = -o->wb;
        return 65536u + a * 65536u / 127u;                  /* p + b p (1 - p): slope 1 + |b| at an end */
    case MV_WARP_PWM:
        m16 = 65536u - a * 64225u / 127u;                    /* the squeeze 1 - 0.98 a, Q16 (>= 1311) */
        o->wq = m16 << 16;                                   /* its end, Q32 */
        o->wk = 0xFFFFFFFFu / m16;                           /* 1 / squeeze, Q16 */
        return o->wk;
    case MV_WARP_ASYMP: case MV_WARP_ASYMM: case MV_WARP_ASYMPM:
        m16 = o->wme == MV_WARP_ASYMM ? 32768u + a * 32112u / 127u : 32768u - a * 32112u / 127u;   /* 1/2 -+ 0.49 a */
        o->wq = m16 << 16;                                   /* the break, Q32 */
        o->wk = 0x80000000u / m16;                           /* 0.5 / m, Q16 */
        o->wk2 = 0x80000000u / (65536u - m16);               /* 0.5 / (1 - m), Q16 */
        return o->wk > o->wk2 ? o->wk : o->wk2;
    case MV_WARP_MIRROR:
        o->wd = (int32_t)(a * 32767u / 127u);                /* the mix of the mirrored read */
        return 131072u;                                      /* (that read runs twice as fast) */
    case MV_WARP_FLIP:
        o->wq = (127u - a) * 33818640u;                      /* the flip point 1 - a, Q32 (2^32 / 127) */
        return 65536u;
    case MV_WARP_QUANT: {                                    /* the step 2^(-7 + 6a) of the range: 128 .. 2 levels */
        const uint32_t e = a * 1536u / 127u, f = e & 255u;   /* the exponent, Q8 (0 .. 6), its fraction */
        const uint32_t m = 256u + f * (168u + 88u * f / 256u) / 256u;   /* 2^(f / 256), Q8 (to 0.3 %) */
        o->wd = (int32_t)(((512u << (e >> 8)) * m) >> 8);    /* the step, Q15 (512 .. 32768) */
        o->wk = 0x80000000u / (uint32_t)o->wd;               /* 1 / step, Q31 */
        return 65536u;
    }
    default:
        return 65536u;
    }
}
/* BEND: q = p + b p (1 - p), Q32 (b Q15, |b| <= 1: monotonic, 0 and 1 stay put) */
static inline uint32_t warp_bend(uint32_t ph, int32_t b)
{
    const uint32_t x = ph >> 2;                              /* Q30 */
    const int32_t d = (int32_t)(((uint64_t)x * (0x40000000u - x)) >> 30);   /* x (1 - x), Q30, <= 2^28 */
    return (uint32_t)((int32_t)x + (int32_t)(((int64_t)d * b) >> 15)) << 2;
}
/* ASYM: [0, m) -> [0, 1/2), [m, 1) -> [1/2, 1), straight; k1 = 0.5 / m, k2 = 0.5 / (1 - m), Q16 */
static inline uint32_t warp_asym(uint32_t ph, uint32_t m, uint32_t k1, uint32_t k2)
{
    return ph < m ? (uint32_t)(((uint64_t)ph * k1) >> 16) : 0x80000000u + (uint32_t)(((uint64_t)(ph - m) * k2) >> 16);
}
/* the read phase for phase ph; *g the window's gain (Q15, 32768: none); *q2 MIRROR's second read */
static inline uint32_t warp_q(const mv_osc_t *o, uint32_t ph, int32_t *g, uint32_t *q2)
{
    *g = 32768;
    switch (o->wme) {
    case MV_WARP_SYNCW: case MV_WARP_SYNCH:
        if (o->wme == MV_WARP_SYNCW || ph >= 0x80000000u) {
            const int32_t sn = MV_SINE_Q15[ph >> 23];       /* sin(pi p), Q15 (>= 0) */
            *g = 32768 - (int32_t)(((int64_t)o->wd * (32768 - ((sn * sn) >> 15))) >> 15);
        }
        /* fall through */
    case MV_WARP_SYNC:
        return (uint32_t)(((uint64_t)ph * o->wk) >> 16);   /* frac(p x ratio): Q32 wraps */
    case MV_WARP_BENDP: case MV_WARP_BENDM:
        return warp_bend(ph, o->wb);
    case MV_WARP_BENDPM:
        return ph < 0x80000000u ? warp_bend(ph << 1, o->wb) >> 1 : 0x80000000u + (warp_bend(ph << 1, -o->wb) >> 1);
    case MV_WARP_PWM:
        return ph < o->wq ? (uint32_t)(((uint64_t)ph * o->wk) >> 16) : 0u;   /* past the end: the start's value */
    case MV_WARP_ASYMP: case MV_WARP_ASYMM:
        return warp_asym(ph, o->wq, o->wk, o->wk2);
    case MV_WARP_ASYMPM:                                     /* + in the first half, - (the break mirrored) in the second */
        return ph < 0x80000000u ? warp_asym(ph << 1, o->wq, o->wk, o->wk2) >> 1
                                : 0x80000000u + (warp_asym(ph << 1, 0u - o->wq, o->wk2, o->wk) >> 1);
    case MV_WARP_FLIP:                                       /* past the flip point: upside down */
        if (ph >= o->wq) *g = -32768;
        return ph;
    case MV_WARP_QUANT:                                      /* (the level: wt_quant) */
        return ph;
    default:                                                 /* MIRROR: forward, then back, twice as fast */
        *q2 = ph < 0x80000000u ? ph << 1 : (0u - ph) << 1;
        return ph;
    }
}
/* QUANT: v (Q15) to the middle of its step (o->wd), held in range */
static inline int32_t wt_quant(const mv_osc_t *o, int32_t v)
{
    const int32_t u = v < -32768 ? 0 : v > 32767 ? 65535 : v + 32768;
    const int32_t w = (int32_t)(((uint64_t)(uint32_t)u * o->wk) >> 31) * o->wd + o->wd / 2 - 32768;
    return w > 32767 ? 32767 : w;
}
/* the WT reader (as WAVE_LOOPS' JvTRI / WT one) at phase q */
static inline int32_t wt_rd(const mv_osc_t *o, uint32_t q)
{
    const uint32_t lg = o->tlog2, ix = q >> (32u - lg), nx = (ix + 1u) & ((1u << lg) - 1u);
    const int32_t fr = (int32_t)((q << lg) >> 18);
    const int16_t *ta = o->ta, *tb = o->tb;
    const int32_t va = ta[ix] + (((ta[nx] - ta[ix]) * fr) >> 14), vb = tb[ix] + (((tb[nx] - tb[ix]) * fr) >> 14);
    return va + (((vb - va) * o->tm) >> 14);
}
/* one WARPed frame at phase ph */
static inline int32_t wt_warped(const mv_osc_t *o, uint32_t ph)
{
    int32_t g, v;
    uint32_t q2 = 0u;
    const uint32_t q = warp_q(o, ph, &g, &q2);
    v = wt_rd(o, q);
    if (o->wme == MV_WARP_MIRROR) v += (int32_t)(((int64_t)(wt_rd(o, q2) - v) * o->wd) >> 15);
    else if (o->wme == MV_WARP_QUANT) v = wt_quant(o, v);
    return g == 32768 ? v : (int32_t)(((int64_t)v * g) >> 15);
}

void mv_osc_shape(mv_osc_t *o, uint32_t wave, uint32_t ctrl1, int32_t mod_q15)
{
    /* the knob as 0..2^20 (byte / 127, Q20: the JT's float knob to ~1e-6), plus the modulation, clamped */
    int32_t k = mv_clamp((int32_t)((ctrl1 > 127u ? 127u : ctrl1) * 1048576u / 127u) + mod_q15 * 32, 0, 1048576);
    if (wave == MV_W_SQR) {
        uint32_t pw = 0x80000000u + (uint32_t)(((uint64_t)(uint32_t)k * PW_SPAN_Q31) >> 20);   /* Q32 */
        if (pw > PW_MAX_Q32) pw = PW_MAX_Q32;
        o->pw = pw;
        o->dc = (int32_t)(pw >> 16) - 32768;    /* 2 pw - 1, Q15: the DC the width puts on the pulse */
    } else if (wave == MV_W_AJSAW) {
        /* PW d = k x 127/128 (the 87123's 7-bit PW against the counter's low 7 bits: 127 the thinnest), Q32 */
        uint32_t d16;
        o->pw = (uint32_t)k * 127u << 5;        /* Q20 x 127 x 2^5 = Q32 x 127/128 (<= 0xFE000000) */
        d16 = o->pw >> 16;
        /* the gated saw's mean, m = (2 - d - d^2) / 4, as the bipolar Q15 the loop subtracts: m x 65536 */
        o->dc = (int32_t)((131072u - d16 - ((d16 * d16) >> 16)) >> 2);
    } else if (wave == MV_W_SAW) {
        int32_t beta;
        if (k < SAW_KMIN_Q20) k = SAW_KMIN_Q20;
        beta = SAW_B0_Q16 - (int32_t)(((int64_t)SAW_BK_Q16 * k) >> 20);            /* Q16 */
        o->saw_c = (int32_t)(((int64_t)beta * SAW_SCALE_Q16) >> 16);               /* Q16 */
#if MV_TRI_TABLE
    } else if (wave == MV_W_JVTRI) {
        /* SHAPE on the JT's axis: frame position k x 32 (Q16), then the two kept frames around it */
        int32_t pos = k * 2;                    /* Q20 x 32 >> 4 = Q16 on 0..32 */
        uint32_t j = 0, lv = 0;
        while (j < MV_JVTRI_FRAMES - 2u && pos >= (int32_t)MV_JVTRI_KEEP[j + 1] << 16) j++;
        /* Q14: the per-frame products (sample step x fraction) then stay inside 32 bits */
        o->tm = (int32_t)(((pos - ((int32_t)MV_JVTRI_KEEP[j] << 16)) / (MV_JVTRI_KEEP[j + 1] - MV_JVTRI_KEEP[j])) >> 2);
        o->tm = mv_clamp(o->tm, 0, 16384);
        /* mip level: the first whose top harmonic stays under fs/2 at this step (the JT's choice) */
        while (lv + 1u < MV_JVTRI_LEVELS && (uint64_t)MV_JVTRI_HARM[lv] * o->inc > 0x80000000ull) lv++;
        o->tlog2 = MV_JVTRI_LOG2[lv];
        o->ta = MV_JVTRI + j * MV_JVTRI_SPF + MV_JVTRI_OFF[lv];
        o->tb = o->ta + MV_JVTRI_SPF;
#endif
    } else if (wave == MV_W_SINE) {
        /* no shape */
#if MV_WT
    } else if (wave == MV_W_WT) {
        /* SCAN (k) over the bank's waves: the pair around it and the fraction (Q14); the level as JvTRI's */
        const uint32_t nb = o->wtb < MV_WT_BANKS ? o->wtb : 0u;
        const int16_t *bank = MV_WT_TAB + (uint32_t)MV_WT_FIRST[nb] * MV_WT_SPF;   /* its first wave */
        uint32_t nf = MV_WT_N[nb];
#if MV_WT_AUD
        if (aud_n) { bank = aud_tab; nf = aud_n; }   /* auditioning (the editor page): that bank, whatever TABLE */
#endif
        const uint32_t pos = (uint32_t)(((uint64_t)(uint32_t)k * (nf - 1u)) >> 4);   /* Q20 x waves -> Q16 */
        uint32_t j = pos >> 16, lv = 0;
        const uint64_t sl = warp_setup(o);   /* WARP (Kris 11 Dec): the level for its steepest squeeze (OFF: x 1) */
        if (j >= nf - 1u) { j = nf - 2u; o->tm = 16384; }
        else o->tm = (int32_t)((pos & 0xFFFFu) >> 2);
        while (lv + 1u < MV_WT_LEVELS && (uint64_t)MV_WT_HARM[lv] * o->inc * sl > (0x80000000ull << 16)) lv++;
        o->tlog2 = MV_WT_LOG2[lv];
        o->ta = bank + j * MV_WT_SPF + MV_WT_OFF[lv];
        o->tb = o->ta + MV_WT_SPF;
#endif
    } else {
        int32_t g = TRI_GMID_Q16 - (int32_t)(((int64_t)TRI_GK_Q16 * (k - 524288)) >> 20);
        uint32_t q, r, inv;
        g = mv_clamp(g, TRI_GMIN_Q16, TRI_GMAX_Q16);
        o->tri_g = g;
        /* 1/g in Q28 by long division in 32-bit steps (no 64-bit division on the chip): 2^44 / g16 */
        q = 0x80000000u / (uint32_t)g;          /* 2^31 / g16 = 1/g in Q15 */
        r = 0x80000000u - q * (uint32_t)g;      /* remainder, < g < 2^18 */
        inv = (q << 13) + ((r << 13) / (uint32_t)g);   /* Q28 */
        /* the wrap phases (OscCore: (1 -+ 1/g)/4, (3 -+ 1/g)/4), Q32 = Q28 / 4 << 4 = Q28 << 2 */
        o->tri_p[0] = (0x10000000u - inv) << 2;
        o->tri_p[1] = (0x10000000u + inv) << 2;
        o->tri_p[2] = (0x30000000u - inv) << 2;
        o->tri_p[3] = (0x30000000u + inv) << 2;
    }
}

/* The three waves' frame loops, with the phase step as a parameter: STEP advances ph for frame i. One body
 * for the plain, the X-MOD (per-frame step) and the sync-slave (per-frame reset) renders, so the waves cannot
 * drift apart between them. polyBLEP uses the base step in all three, as the JT does (OscCore: _inc). */
#define WAVE_LOOPS(STEP)                                                                               \
    if (wave == MV_W_SQR) {                                                                            \
        uint32_t pw = o->pw;                                                                           \
        int32_t dc = o->dc;                                                                            \
        for (i = 0; i < n; i++) {                                                                      \
            int32_t v;                                                                                 \
            STEP;                                                                                      \
            v = ph < pw ? 32768 : -32768;                                                              \
            v += blep(ph, inc, incq);           /* rising edge at 0 */                                 \
            v -= blep(ph - pw, inc, incq);      /* falling edge at pw */                               \
            out[i] = v - dc;                                                                           \
        }                                                                                              \
    } else if (wave == MV_W_SAW) {                                                                     \
        int32_t c = o->saw_c;                                                                          \
        for (i = 0; i < n; i++) {                                                                      \
            int32_t saw, x, b3;                                                                        \
            STEP;                                                                                      \
            x = (int32_t)(ph >> 16);            /* phase, Q16 (0..65535) */                            \
            saw = x - 32768 - blep(ph, inc, incq);              /* 2ph - 1 (Q15), band-limited */      \
            /* B3 = ph (ph - 1/2)(ph - 1): Q16 * Q16 * Q16 = Q48 in 64 bits, kept as Q30 (|B3| <= 0.048) */ \
            b3 = (int32_t)((((int64_t)x * (x - 32768)) * (x - 65536)) >> 18);                         \
            out[i] = ((saw * SAW_G_Q16) >> 16) - (int32_t)(((int64_t)c * b3) >> 31);   /* -> Q15 */   \
        }                                                                                              \
    } else if (wave == MV_W_AJSAW) {            /* the saw (0..1) gated by a pulse at 2x the pitch, DC removed */ \
        const uint32_t pw = o->pw, pa = pw >> 1, pb = 0x80000000u + (pw >> 1);                        \
        const int32_t dc = o->dc, ha = (int32_t)(pw >> 17), hb = 32768 + ha;   /* gate-on jumps d/2, 1/2 + d/2, Q16 */ \
        for (i = 0; i < n; i++) {                                                                      \
            int32_t v, bh, bb;                                                                         \
            STEP;                                                                                      \
            v = (ph << 1) >= pw ? (int32_t)(ph >> 16) : 0;   /* gate high: the saw, Q16 (2u in Q15) */  \
            bh = blep(ph - 0x80000000u, inc, incq);                                                    \
            bb = blep(ph - pb, inc, incq);                                                             \
            v -= blep(ph, inc, incq);           /* wrap: 1 -> 0 (the gate off with it) */               \
            v -= (bh * 32768) >> 16;            /* half: 1/2 -> 0 */                                   \
            v += (blep(ph - pa, inc, incq) * ha) >> 16;   /* gate on: 0 -> d/2 */                      \
            v += (bb * hb) >> 16;               /* gate on: 0 -> 1/2 + d/2 (PW 0: cancels the half's) */ \
            out[i] = v - dc;                                                                           \
        }                                                                                              \
    } else if (wave == MV_W_WT && o->wme) {     /* WT WARPed (Kris 11 Dec): the read phase moved (wt_warped) */ \
        (void)incq;                                                                                    \
        for (i = 0; i < n; i++) {                                                                      \
            STEP;                                                                                      \
            out[i] = wt_warped(o, ph);                                                                 \
        }                                                                                              \
    } else if (wave == MV_W_JVTRI || wave == MV_W_WT) {   /* (WT: the same reader, its bank's tables) */ \
        const int16_t *ta = o->ta, *tb = o->tb;                                                        \
        const int32_t tm = o->tm;                                                                      \
        const uint32_t lg = o->tlog2, sh = 32u - lg, mask = (1u << lg) - 1u;                          \
        (void)incq;                                                                                    \
        for (i = 0; i < n; i++) {                                                                      \
            uint32_t ix, nx;                                                                           \
            int32_t fr, va, vb;                                                                        \
            STEP;                                                                                      \
            ix = ph >> sh; nx = (ix + 1u) & mask;                                                      \
            fr = (int32_t)((ph << lg) >> 18);   /* position within the sample step, Q14 */             \
            va = ta[ix] + (((ta[nx] - ta[ix]) * fr) >> 14);   /* (|diff| < 2^16, x 2^14: 32-bit) */  \
            vb = tb[ix] + (((tb[nx] - tb[ix]) * fr) >> 14);                                            \
            out[i] = va + (((vb - va) * tm) >> 14);   /* between the two SHAPE frames */               \
        }                                                                                              \
    } else if (wave == MV_W_SINE) {             /* 1024-step table, linear (-120 dB): no edges to band-limit */ \
        (void)incq;                                                                                    \
        for (i = 0; i < n; i++) {                                                                      \
            uint32_t ix;                                                                               \
            int32_t s0;                                                                                \
            STEP;                                                                                      \
            ix = ph >> 22;                                                                             \
            s0 = MV_SINE_Q15[ix];                                                                      \
            out[i] = s0 + (((MV_SINE_Q15[ix + 1u] - s0) * (int32_t)((ph >> 8) & 0x3FFFu) + 8192) >> 14); \
        }                                                                                              \
    } else {                                                                                           \
        int32_t g = o->tri_g;                                                                          \
        uint32_t pa = o->tri_p[0], pb = o->tri_p[1], pc = o->tri_p[2], pd = o->tri_p[3];             \
        for (i = 0; i < n; i++) {                                                                      \
            int32_t tri, v;                                                                            \
            STEP;                                                                                      \
            tri = ph < 0x80000000u ? (int32_t)(ph >> 15) - 32768 : 98304 - (int32_t)(ph >> 15);       \
            v = (int32_t)(((int64_t)tri * g) >> 16);   /* g * tri, Q15 (|v| < 3) */                   \
            /* wrap into -1..+1, decided by the phase against the same four jump phases the            \
             * band-limiting uses, never by the value (a value test can disagree by a frame and leave  \
             * a full-height spike) */                                                                 \
            if (ph < pa) v += 65536;            /* rising, below -1 */                                 \
            else if (ph >= pb && ph < pc) v -= 65536;   /* above +1 (both sides of the peak) */        \
            else if (ph >= pd) v += 65536;      /* falling, below -1 */                                \
            v -= blep(ph - pa, inc, incq) + blep(ph - pb, inc, incq);   /* jumps of -2 */             \
            v += blep(ph - pc, inc, incq) + blep(ph - pd, inc, incq);   /* jumps of +2 */             \
            out[i] = v;                                                                                \
        }                                                                                              \
    }

void mv_osc_render(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n)
{
    uint32_t ph = o->ph, inc = o->inc, incq = (inc >> 15) | 1u, i;
    WAVE_LOOPS(ph += inc)
    o->ph = ph;
}

void mv_osc_render_fm(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n, const int32_t *dinc)
{
    /* through-zero: a negative step runs the phase backwards; Q32 wraps both ways (and over several cycles a
     * frame) by itself, so no fold is needed (the JT's floorf) */
    uint32_t ph = o->ph, inc = o->inc, incq = (inc >> 15) | 1u, i;
    WAVE_LOOPS(ph += inc + (uint32_t)dinc[i])
    o->ph = ph;
}

void mv_osc_render_sync(mv_osc_t *o, uint32_t wave, int32_t *out, uint32_t n, const uint32_t *reset)
{
    uint32_t ph = o->ph, inc = o->inc, incq = (inc >> 15) | 1u, i;
    WAVE_LOOPS(ph = reset[i] == MV_NO_RESET ? ph + inc : reset[i])
    o->ph = ph;
}

/* ==== the screens' picture of a WT bank (mv_osc.h) ==== */
int32_t mv_wt_draw(uint32_t bank, uint32_t ctrl1, uint32_t ph16)
{
#if MV_WT
    const uint32_t nb = bank < MV_WT_BANKS ? bank : 0u;
    const int16_t *w0 = MV_WT_TAB + (uint32_t)MV_WT_FIRST[nb] * MV_WT_SPF;   /* the bank's first wave */
    uint32_t nf = MV_WT_N[nb];
#if MV_WT_AUD
    if (aud_n) { w0 = aud_tab; nf = aud_n; }    /* auditioning: its picture, as it plays */
#endif
    const uint32_t pos = (ctrl1 > 127u ? 127u : ctrl1) * (nf - 1u) * 256u / 127u;   /* Q8 waves */
    const uint32_t j = pos >> 8 >= nf - 1u ? nf - 2u : pos >> 8, fr = pos - (j << 8);   /* (fr 256 at the top) */
    const int16_t *a = w0 + j * MV_WT_SPF + MV_WT_OFF[2], *b = a + MV_WT_SPF;
    const uint32_t i = (ph16 & 0xFFFFu) >> 10;  /* level 2: 64 samples */
    return (a[i] * (int32_t)(256u - fr) + b[i] * (int32_t)fr) >> 9;   /* Q15 -> Q14 */
#else
    (void)bank; (void)ctrl1;
    return (int32_t)(ph16 & 0xFFFFu) / 2 - 16384;   /* (no tables: SAW plays) */
#endif
}

/* ==== the screens' stack of a WT bank (mv_osc.h) ==== */
#if MV_WT
static const int16_t *wt_bank(uint32_t bank, uint32_t *nf)   /* its first wave and its count, as mv_wt_draw finds them */
{
    const uint32_t nb = bank < MV_WT_BANKS ? bank : 0u;
#if MV_WT_AUD
    if (aud_n) { *nf = aud_n; return aud_tab; }
#endif
    *nf = MV_WT_N[nb];
    return MV_WT_TAB + (uint32_t)MV_WT_FIRST[nb] * MV_WT_SPF;
}
#endif

uint32_t mv_wt_n(uint32_t bank)
{
#if MV_WT
    uint32_t nf;
    (void)wt_bank(bank, &nf);
    return nf;
#else
    (void)bank;
    return 0u;
#endif
}

int32_t mv_wt_frame(uint32_t bank, uint32_t j, uint32_t ph16)
{
#if MV_WT
    uint32_t nf;
    const int16_t *w0 = wt_bank(bank, &nf);
    const int16_t *a;
    const uint32_t i = (ph16 & 0xFFFFu) >> 10, fr = ph16 & 1023u;   /* level 2: 64 samples, linear between them */
    if (j >= nf) j = nf - 1u;
    a = w0 + j * MV_WT_SPF + MV_WT_OFF[2];
    return (a[i] * (int32_t)(1024u - fr) + a[(i + 1u) & 63u] * (int32_t)fr) >> 11;   /* Q15 -> Q14 */
#else
    (void)bank; (void)j;
    return (int32_t)(ph16 & 0xFFFFu) / 2 - 16384;
#endif
}

int32_t mv_wt_frame_warp(uint32_t bank, uint32_t j, uint32_t ph16, uint32_t warp, uint32_t amount)
{
    mv_osc_t t = {0};
    int32_t g, v;
    uint32_t q, q2 = 0u;
    t.wm = (uint8_t)(warp < MV_WARP_N ? warp : 0u); t.wa = (uint8_t)(amount > 127u ? 127u : amount);
    (void)warp_setup(&t);
    if (!t.wme) return mv_wt_frame(bank, j, ph16);
    q = warp_q(&t, (ph16 & 0xFFFFu) << 16, &g, &q2);
    v = mv_wt_frame(bank, j, q >> 16);
    if (t.wme == MV_WARP_MIRROR) v += (int32_t)(((int64_t)(mv_wt_frame(bank, j, q2 >> 16) - v) * t.wd) >> 15);
    else if (t.wme == MV_WARP_QUANT) v = wt_quant(&t, v * 2) / 2;   /* (the picture is Q14) */
    return g == 32768 ? v : (int32_t)(((int64_t)v * g) >> 15);
}

uint32_t mv_wt_pos(const mv_osc_t *o, uint32_t bank)
{
#if MV_WT
    uint32_t nf, j;
    const uintptr_t b0 = (uintptr_t)wt_bank(bank, &nf), a = (uintptr_t)o->ta;
    if (nf < 2u || a < b0 || a >= b0 + (uintptr_t)nf * MV_WT_SPF * sizeof(int16_t)) return MV_WT_NOPOS;   /* not this bank */
    j = (uint32_t)((a - b0) / sizeof(int16_t)) / MV_WT_SPF;   /* the lower wave of the pair (any level) */
    return (j << 8) + ((uint32_t)o->tm >> 6);   /* + its fraction, Q14 -> Q8 (16384: the top wave, 256) */
#else
    (void)o; (void)bank;
    return MV_WT_NOPOS;
#endif
}

/* ==== Super Saw (law and cost in mv_osc.h) ==== */
#include "mv_tables.h"

/* Szabo table 1: each voice's frequency offset at full detune, Q31 (centre 0) */
static const int32_t SSAW_OFF_Q31[7] = {
    -236272873, -135043199, -41926526, 0, 42761145, 133499137, 230752315};   /* -0.11002313 .. 0.10745242 */

void mv_ssaw_key(mv_ssaw_t *s)
{
    uint32_t i, x = s->rng ? s->rng : 0xA5A5A5A5u;
    for (i = 0; i < 7u; i++) {                  /* the JT: (x >> 8) / 2^24 -> the same phases in Q32 */
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        s->ph[i] = (x >> 8) << 8;
    }
    s->rng = x;
}

void mv_ssaw_set(mv_ssaw_t *s, uint32_t inc, uint32_t detune, uint32_t mix)
{
    uint32_t i, pos, fr, depth, m, w;
    uint64_t den;
    int32_t c, sd;
    if (detune > 127u) detune = 127u;
    if (mix > 127u) mix = 127u;
    if (s->key_ok && s->key_inc == inc && s->key_det == detune && s->key_mix == mix) return;   /* nothing moved */
    s->key_inc = inc; s->key_det = (uint8_t)detune; s->key_mix = (uint8_t)mix; s->key_ok = 1;
    /* depth: the LUT at detune / 127 over 255 steps (index Q8), linear between entries; 0 is exact unison */
    pos = detune * 255u * 256u / 127u;
    i = pos >> 8; fr = pos & 255u;
    depth = i >= 255u ? MV_SSAW_DETUNE_Q24[255] :
            MV_SSAW_DETUNE_Q24[i] + (uint32_t)(((uint64_t)(MV_SSAW_DETUNE_Q24[i + 1] - MV_SSAW_DETUNE_Q24[i]) * fr) >> 8);
    for (i = 0; i < 7u; i++) {                  /* inc x (1 + offset x depth) */
        int64_t d = ((int64_t)SSAW_OFF_Q31[i] * depth) >> 24;   /* Q31 */
        s->inc[i] = inc + (uint32_t)(int32_t)(((int64_t)inc * d) >> 31);
    }
    /* gains (Szabo polynomials, JP law), m = mix / 127 in Q16 */
    m = mix * 65536u / 127u;
    c = 65395 - (int32_t)(((int64_t)36285 * m) >> 16);                       /* -0.55366 m + 0.99785, Q16 */
    sd = 2908 + (int32_t)(((int64_t)84155 * m) >> 16)
       - (int32_t)(((((int64_t)48342 * m) >> 16) * m) >> 16);               /* -0.73764 m^2 + 1.2841 m + 0.044372 */
    s->gc = mv_clamp(c, 0, 65536) >> 1;         /* Q15 */
    s->gs = mv_clamp(sd, 0, 65536) >> 1;
    /* high-pass alpha = 1 / (1 + w), w = 2 pi f / fs = 2 pi inc / 2^32: Q31 = 2^61 / (2^30 + w 2^30), w 2^30 =
     * 2 pi inc / 4; the denominator normalised to 32 bits for the division (f >= 1 Hz, as the JT) */
    w = inc < 97392u ? 97392u : inc;            /* 1 Hz */
    den = (1ull << 30) + ((uint64_t)w * 1686629713u >> 30);   /* 2 pi / 4 in Q30 = 1686629713 */
    {
        uint32_t sh = 0;
        while (den >> 32) { den >>= 1; sh++; }
        s->hpa = mv_udiv64_32(1ull << (61 - sh), (uint32_t)den);
    }
}

void mv_ssaw_render(mv_ssaw_t *s, int32_t *out, uint32_t n)
{
    /* The six side saws share one gain, so they are summed first and multiplied once; the seven are written out
     * (no inner loop). Same maths as the JT's sum of v_k x gain_k: the rounding moves from each term to the sum
     * (finer, not coarser: the sum is taken in Q24 from exact integer products). */
    uint32_t i, p0 = s->ph[0], p1 = s->ph[1], p2 = s->ph[2], p3 = s->ph[3], p4 = s->ph[4], p5 = s->ph[5], p6 = s->ph[6];
    const uint32_t i0 = s->inc[0], i1 = s->inc[1], i2 = s->inc[2], i3 = s->inc[3], i4 = s->inc[4], i5 = s->inc[5],
                   i6 = s->inc[6];
    const int32_t gc = s->gc, gs = s->gs;
    const uint32_t a = s->hpa;
    int32_t hx = s->hx, hy = s->hy;
    for (i = 0; i < n; i++) {
        /* naive saws 2 ph - 1 in Q15, read before the step: centre, and the six sides together (+-6 x 2^15) */
        int32_t c = (int32_t)(p3 >> 16) - 32768;
        int32_t sd = (int32_t)(p0 >> 16) + (int32_t)(p1 >> 16) + (int32_t)(p2 >> 16)
                   + (int32_t)(p4 >> 16) + (int32_t)(p5 >> 16) + (int32_t)(p6 >> 16) - 6 * 32768;
        int32_t sum, y;
        p0 += i0; p1 += i1; p2 += i2; p3 += i3; p4 += i4; p5 += i5; p6 += i6;
        sum = (int32_t)(((int64_t)c * gc + (int64_t)sd * gs) >> 6);   /* Q30 -> Q24 */
        /* one-pole high-pass: y = a (y + x - x_prev), Q24, rounded */
        hy = (int32_t)(((int64_t)a * ((int64_t)hy + sum - hx) + (1ll << 30)) >> 31);
        hx = sum;
        /* x 0.71 (Q15 23265) and Q24 -> Q15, then the +-3 bound */
        y = (int32_t)(((int64_t)hy * 23265) >> 24);
        out[i] = mv_clamp(y, -3 * 32768, 3 * 32768);
    }
    s->ph[0] = p0; s->ph[1] = p1; s->ph[2] = p2; s->ph[3] = p3; s->ph[4] = p4; s->ph[5] = p5; s->ph[6] = p6;
    s->hx = hx; s->hy = hy;
}

/* ==== HYPERSAW (OSC1 10; the law and its tables in mv_osc.h, firmware/gen/mv_hsaw.h) ==== */
#include "mv_hsaw.h"

static const uint8_t HSAW_KNOT[9] = {0, 32, 64, 80, 96, 104, 112, 120, 127};   /* raw: 1..9 whole saws */

uint32_t mv_hsaw_layout(uint32_t spread, uint32_t density, int32_t *cents_q16, int32_t *gain_q15)
{
    uint32_t j = 0, k = 0, i, nf, a, b, span;
    int32_t x0, sp, g, t16, step;
    if (spread > 127u) spread = 127u;
    if (density > 127u) density = 127u;
    while (j + 2u < MV_HSAW_NDENS && MV_HSAW_DENS[j + 1u].raw <= density) j++;   /* the table rows around DENSITY */
    span = (uint32_t)(MV_HSAW_DENS[j + 1u].raw - MV_HSAW_DENS[j].raw);
    t16 = (int32_t)(((density - MV_HSAW_DENS[j].raw) << 16) / span);
    if (t16 > 65536) t16 = 65536;
    x0 = MV_HSAW_DENS[j].x0 + (int32_t)(((int64_t)(MV_HSAW_DENS[j + 1u].x0 - MV_HSAW_DENS[j].x0) * t16) >> 16);
    sp = MV_HSAW_DENS[j].sp + (int32_t)(((int64_t)(MV_HSAW_DENS[j + 1u].sp - MV_HSAW_DENS[j].sp) * t16) >> 16);
    g = MV_HSAW_DENS[j].g + (int32_t)(((int64_t)(MV_HSAW_DENS[j + 1u].g - MV_HSAW_DENS[j].g) * t16) >> 16);
    step = MV_HSAW_STEP_Q16[spread];
    while (k + 1u < 9u && HSAW_KNOT[k + 1u] <= density) k++;   /* k + 1 full saws */
    nf = k + 1u;
    for (i = 0; i < nf; i++) {
        cents_q16[i] = (int32_t)(((int64_t)(x0 + (int32_t)i * sp) * step) >> 16);
        gain_q15[i] = g;
    }
    if (nf < 9u) {                              /* the top saw fading in: measured lead 0.2 / 0.5 / 0.8 raw for
                                                   segments of 32 / 16 / 8 (the last, 120..127, as 8) */
        int32_t f15;
        a = HSAW_KNOT[k]; b = HSAW_KNOT[k + 1u];
        span = b - a < 8u ? 8u : b - a;
        f15 = (int32_t)((((density - a) * 10u + (span == 32u ? 2u : span == 16u ? 5u : 8u)) << 15) / (span * 10u));
        if (f15 > 32768) f15 = 32768;
        if (f15 > 0) {
            cents_q16[nf] = (int32_t)(((int64_t)(x0 + (int32_t)nf * sp) * step) >> 16);
            gain_q15[nf] = (int32_t)(((int64_t)g * f15) >> 15);
            return nf + 1u;
        }
    }
    return nf;
}

/* 2^(cents / 1200), Q30, for |cents| < 200 (Q16 in): e^y to the y^4 term, y = cents ln2 / 1200 (|y| < 0.12: < 2e-7) */
static uint32_t hsaw_ratio(int32_t cents_q16)
{
    const int64_t one = 1ll << 30, y = ((int64_t)cents_q16 * 620218) >> 16;   /* Q30 */
    const int64_t y2 = (y * y) >> 30, y3 = (y2 * y) >> 30, y4 = (y3 * y) >> 30;
    return (uint32_t)(one + y + y2 / 2 + y3 / 6 + y4 / 24);
}

static uint32_t hsaw_isqrt(uint32_t v)          /* floor(sqrt(v)) */
{
    uint32_t r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return r;
}

void mv_hsaw_init(mv_hsaw_t *h, uint32_t seed)
{
    uint32_t i, k;
    for (i = 0; i < MV_HSAW_N; i++) h->ph[i] = h->inc[i] = h->rinc[i] = h->r[i] = h->rr[i] = 0;
    for (i = 0; i < 4u; i++) for (k = 0; k < 3u; k++) h->tail[i][k] = 0;
    h->g = h->gn = h->gs = h->gb = 0; h->sub = 0; h->rng = seed; h->key_inc = 0;
    h->key_s = h->key_d = h->key_v = h->key_ok = 0; h->n = 0;
}

void mv_hsaw_key(mv_hsaw_t *h)
{
    uint32_t i, x = h->rng ? h->rng : 0xA5A5A5A5u;
    for (i = 0; i < MV_HSAW_N; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        h->ph[i] = (x >> 8) << 8;
    }
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    h->sub = x >> 23;                           /* nine random sub squares */
    h->rng = x;
}

void mv_hsaw_set(mv_hsaw_t *h, uint32_t inc, uint32_t spread, uint32_t density, uint32_t sub)
{
    uint32_t i, rinc;
    if (spread > 127u) spread = 127u;
    if (density > 127u) density = 127u;
    if (sub > 127u) sub = 127u;
    if (inc < 65537u) inc = 65537u;             /* (0.7 Hz: rinc stays 32-bit) */
    if (!h->key_ok || h->key_s != spread || h->key_d != density || h->key_v != sub) {
        int32_t c[MV_HSAW_N], g[MV_HSAW_N], b;
        uint32_t n = mv_hsaw_layout(spread, density, c, g), j = sub >> 4, fr = sub & 15u;
        for (i = 0; i < n; i++) { h->r[i] = hsaw_ratio(c[i]); h->rr[i] = hsaw_ratio(-c[i]); }
        h->n = (uint8_t)n; h->g = g[0];
        h->gn = n > 1u && g[n - 1u] != g[0] ? g[n - 1u] : g[0];
        /* SUB: the table every 16 raw (its last step 112 -> 127 is 15), linear; the saws sqrt(1 - sub^2) */
        b = j >= 8u ? MV_HSAW_SUB_Q15[8] : MV_HSAW_SUB_Q15[j]
            + (int32_t)((MV_HSAW_SUB_Q15[j + 1u] - MV_HSAW_SUB_Q15[j]) * (int32_t)fr / (j == 7u ? 15 : 16));
        if (sub == 127u) b = 32768;
        h->gb = b;
        h->gs = (int32_t)hsaw_isqrt((uint32_t)((1 << 30) - b * b));
        h->key_s = (uint8_t)spread; h->key_d = (uint8_t)density; h->key_v = (uint8_t)sub;
        h->key_ok = 1; h->key_inc = 0;          /* the steps follow */
    }
    if (h->key_inc != inc) {                    /* the pitch moved: each saw's step, and its reciprocal (one division) */
        h->key_inc = inc;
        rinc = mv_udiv64_32(1ull << 48, inc);
        for (i = 0; i < h->n; i++) {
            const uint64_t s = ((uint64_t)inc * h->r[i]) >> 30, q = ((uint64_t)rinc * h->rr[i]) >> 30;
            h->inc[i] = s > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)s;
            h->rinc[i] = q > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)q;
        }
    }
}

/* the four BLEP taps for a step of height hgt (raw units: +-2^16 a full saw's jump), the fraction f16 (Q16) of a frame
 * after it */
static inline void hsaw_blep(int32_t *a, int32_t hgt, uint32_t f16)
{
    const uint32_t ix = f16 >> 9, fr = f16 & 511u;
    uint32_t t;
    for (t = 0; t < 4u; t++) {
        const int32_t r0 = MV_HSAW_BLEP_Q15[t][ix], r = r0 + (((MV_HSAW_BLEP_Q15[t][ix + 1u] - r0) * (int32_t)fr) >> 9);
        a[t] += (int32_t)(((int64_t)hgt * r) >> 15);
    }
}

/* The saws are summed raw (+-2^15 each, no gain) into two sums, the full saws and the fading top one (and the same two
 * for the sub squares when SUB > 0), then each sum takes its gain once a frame: 2 (4) multiplies a frame, not one a
 * saw. Frame k's value goes to sum[k + 2]; a step's four taps to sum[k .. k + 3]; the last 3 carry, raw, to the next
 * block (so the output does not depend on the block size). */
static void hsaw_chunk(mv_hsaw_t *h, int32_t *out, uint32_t n)
{
    int32_t sf[MV_HSAW_MAXN + 3u], st[MV_HSAW_MAXN + 3u], qf[MV_HSAW_MAXN + 3u], qt[MV_HSAW_MAXN + 3u];   /* (304 B: CPU1
                                                   renders voices on a 2 KiB stack, app.ld) */
    uint32_t i, k, sub = h->sub;
    const uint32_t ns = h->n, top = h->gn != h->g ? ns - 1u : ns, subs = h->gb != 0;
    const int32_t gf = (int32_t)(((int64_t)h->g * h->gs) >> 15), gt = (int32_t)(((int64_t)h->gn * h->gs) >> 15);
    const int32_t bf = (int32_t)(((int64_t)h->g * h->gb) >> 15), bt = (int32_t)(((int64_t)h->gn * h->gb) >> 15);
    for (k = 0; k < 3u; k++) { sf[k] = h->tail[0][k]; st[k] = h->tail[1][k]; qf[k] = h->tail[2][k]; qt[k] = h->tail[3][k]; }
    for (k = 3u; k < n + 3u; k++) sf[k] = st[k] = 0;
    if (subs) for (k = 3u; k < n + 3u; k++) qf[k] = qt[k] = 0;
    for (i = 0; i < ns; i++) {
        int32_t *sa = i < top ? sf : st, *sq = i < top ? qf : qt;
        const uint32_t inc = h->inc[i], rinc = h->rinc[i], bit = 1u << i;
        uint32_t ph = h->ph[i];
        if (!subs) {                            /* saws only (the FM-1: no SUB knob yet) */
            for (k = 0; k < n; k++) {
                ph += inc;
                sa[k + 2u] += (int32_t)(ph >> 16) - 32768;
                if (ph < inc) {
                    const uint32_t f16 = (uint32_t)(((uint64_t)ph * rinc) >> 32);
                    hsaw_blep(sa + k, -65536, f16 > 65535u ? 65535u : f16);
                }
            }
        } else {
            uint32_t s = sub & bit;
            for (k = 0; k < n; k++) {
                ph += inc;
                sa[k + 2u] += (int32_t)(ph >> 16) - 32768;
                sq[k + 2u] += s ? 32767 : -32768;
                if (ph < inc) {
                    const uint32_t f16 = (uint32_t)(((uint64_t)ph * rinc) >> 32), f = f16 > 65535u ? 65535u : f16;
                    s ^= bit;
                    hsaw_blep(sa + k, -65536, f);
                    hsaw_blep(sq + k, s ? 65535 : -65535, f);
                }
            }
            sub = (sub & ~bit) | s;
        }
        h->ph[i] = ph;
    }
    h->sub = sub;
    for (k = 0; k < 3u; k++) {                  /* the carry, raw (the sub's sums hold their last carry while unused) */
        h->tail[0][k] = sf[n + k]; h->tail[1][k] = st[n + k];
        if (subs) { h->tail[2][k] = qf[n + k]; h->tail[3][k] = qt[n + k]; }
    }
    if (subs) {                                 /* each sum's gain */
        for (k = 0; k < n; k++) {
            const int64_t v = (int64_t)sf[k] * gf + (int64_t)st[k] * gt + (int64_t)qf[k] * bf + (int64_t)qt[k] * bt;
            out[k] = mv_clamp((int32_t)(v >> 15), -3 * 32768, 3 * 32768);
        }
    } else {
        for (k = 0; k < n; k++)
            out[k] = mv_clamp((int32_t)(((int64_t)sf[k] * gf + (int64_t)st[k] * gt) >> 15), -3 * 32768, 3 * 32768);
    }
}

void mv_hsaw_render(mv_hsaw_t *h, int32_t *out, uint32_t n)
{
    while (n) {                                 /* in pieces of MV_HSAW_MAXN (the voices' blocks are one: MV_CTL) */
        const uint32_t m = n < MV_HSAW_MAXN ? n : MV_HSAW_MAXN;
        hsaw_chunk(h, out, m);
        out += m; n -= m;
    }
}

/* ==== Feedback oscillator (the loops and their formats in mv_osc.h) ==== */
/* the JP's coefficient bytes */
#define JF_SAW_IN    70                          /* / 128: the saw into the loop sum */
#define JF_TAP1_IN   40                          /* / 128: the one-period tap into the sum */
#define JF_FB_SCALE  51u                         /* / 64: the FEEDBACK gain at the knob's top */
#define JF_LOOP_OUT  42                          /* / 64: written to the line */
#define JF_MASK      (MV_JFBK_LEN - 1u)
#define JF_MAX_INC   1932735283u                 /* the JT's 0.45 fs as a phase step */

/* ---- the JP's exact loop at 88.2 kHz (A4, 8 Dec 2026): our own integer write-up, bit-for-bit the JT-8000's
 * JpFeedbackOsc::loopStep (tools/compare/cmp_jfbk.cpp) and, through it, the JE-8086 trace. Q23 words (+-2^23 = +-1),
 * every shift rounds down, sat24 clips: keep them exactly as written, the rounding IS the behaviour ---- */
#define JX_MAX_PER   ((int32_t)(MV_JFBK_LEN - 2u) * 512)    /* longest period, 1/512 loop sample */
/* the exact loop plays a note whose period (in 88.2 kHz samples, 2^33 / inc) fits the line: inc >= 2^33 / (LEN - 2) */
#define JX_MIN_INC   ((uint32_t)((((uint64_t)1 << 33) + (MV_JFBK_LEN - 3u)) / (MV_JFBK_LEN - 2u)))
/* 2:1 half-band decimator, 88.2 -> 44.1 kHz, Q15 (our design: flat to 18 kHz, 53 dB down from 26.1 kHz). Taps at
 * odd distances 1, 3 .. 15 from the centre; the even ones are zero */
#define JX_HB_C      16418
static const int32_t JX_HB[8] = {10373, -3255, 1727, -1019, 607, -346, 181, -93};
/* output level, Q12: FEEDBACK 0 sits where the 44.1 kHz loop (and the JT) put it. With the half-band's Q15 gain and the
 * loop's Q23 words: out Q15 = acc x 3.5785 >> 35 */
#define JX_OUT_Q12   14658

static inline int32_t jx_sat24(int32_t v) { return v > 0x7fffff ? 0x7fffff : (v < -0x800000 ? -0x800000 : v); }
static inline int32_t jx_wrap24(int32_t v) { return (int32_t)((uint32_t)v << 8) >> 8; }
/* the JP's delay-RAM word: 14-bit mantissa, 2-bit exponent (the smallest exponent that fits); decoding rounds down */
static inline int16_t jx_pack(int32_t v)
{
    int e;
    for (e = 0; e < 4; e++) {
        const int32_t m = v >> (4 + 2 * e);
        if (m >= -8192 && m <= 8191) return (int16_t)(uint16_t)((uint32_t)(m & 0x3fff) | ((uint32_t)e << 14));
    }
    return 0;
}
static inline int32_t jx_unpack(int16_t c)
{
    const uint32_t u = (uint16_t)c;
    return ((int32_t)(u & 0x1fffu) - (int32_t)(u & 0x2000u)) * (1 << (4 + 2 * (int32_t)(u >> 14)));
}
/* a tap vo (1/4096 loop sample) back: the JP's 7-bit linear interpolation (weights 127/128), doubled and clipped */
static inline int32_t jx_tap(const int16_t *line, uint32_t pos, int32_t vo)
{
    const int32_t d = vo >> 12, f7 = (vo >> 5) & 0x7f;
    const int32_t a = jx_unpack(line[(pos + (uint32_t)d) & JF_MASK]);
    const int32_t b = jx_unpack(line[(pos + (uint32_t)d + 1u) & JF_MASK]);
    return jx_sat24(2 * ((a * (127 - f7)) >> 7) + 2 * ((b * f7) >> 7));
}

/* one loop sample (88.2 kHz); returns the JP's output word 23/64 w, Q23 */
static int32_t jx_step(mv_jfbk_t *f)
{
    int16_t *const line = f->line;
    const uint32_t pos = f->xpos;
    const int32_t per = f->xper, h = f->xh, g = f->xg;
    /* tap delays: d1 = P, d2 = P (0.5 + h), from the period glide (the JP's own arithmetic, low byte included) */
    const int32_t vo1 = 8 * per;
    const int32_t coef0 = jx_sat24(((h * 64) >> 7) + 0x200000);
    const int32_t vo2 = ((per * (coef0 >> 16)) >> 3) + (((per >> 7) * ((coef0 >> 9) & 0x7f)) >> 3);
    const int32_t b1 = jx_tap(line, pos, vo1), b2 = jx_tap(line, pos, vo2);
    /* FEEDBACK gain 51/64 g: the 8-bit coefficient and its 7-bit refinement */
    const int32_t coef2 = jx_sat24((g * 51) >> 6);
    const int32_t s = jx_sat24(((f->xx * JF_SAW_IN) >> 7) + ((b1 * JF_TAP1_IN) >> 7)
                               + ((b2 * (coef2 >> 16)) >> 7) + (((b2 >> 7) * ((coef2 >> 9) & 0x7f)) >> 7));
    /* 0.998 s + the servo, which then integrates -u/256 */
    const int32_t u = jx_sat24(((s * 127) >> 7) + (((s >> 7) * 96) >> 7) + f->xI);
    const int32_t w = jx_sat24((u * JF_LOOP_OUT) >> 6);
    f->xI = jx_sat24(((u * -1) >> 7) + (((u >> 7) * 64) >> 7) + f->xI);
    line[pos & JF_MASK] = jx_pack(w);
    /* the glides, inside the loop, rounding down: from below they stop just short of the target, on purpose */
    f->xper = jx_sat24((jx_sat24(f->xperT - per) >> 7) + per);
    f->xh   = jx_sat24((((jx_sat24(f->xhT - h) >> 7) * 8) >> 7) + h);
    f->xg   = jx_sat24((((jx_sat24(f->xgT - g) >> 7) * 8) >> 7) + g);
    f->xx   = jx_wrap24(f->xx + f->xinc);
    f->xpos = pos - 1u;
    return jx_sat24((w * 23) >> 6);
}

static void jx_render(mv_jfbk_t *f, int32_t *out, uint32_t n)
{
    uint32_t i, hn = f->hn;
    int32_t *const hb = f->hist;
    for (i = 0; i < n; i++) {
        int64_t acc;
        int k;
        hb[hn++ & 31u] = jx_step(f);
        hb[hn++ & 31u] = jx_step(f);
        /* the half-band's centre is 15 loop samples back from the newest */
        acc = (int64_t)JX_HB_C * hb[(hn - 16u) & 31u];
        for (k = 0; k < 8; k++)
            acc += (int64_t)JX_HB[k] * (hb[(hn - 16u - (uint32_t)(2 * k + 1)) & 31u] + hb[(hn - 16u + (uint32_t)(2 * k + 1)) & 31u]);
        out[i] = (int32_t)((acc * JX_OUT_Q12) >> 35);
    }
    f->hn = hn;
}

/* ---- the 44.1 kHz loop (A2): plays the notes too low for the exact loop's line (the hybrid, Kris 8 Dec 2026) ---- */
#define JF_OUT_Q15   42852                       /* JT kOutGain (1 / 1.4) / 0.5462 */
#define JF_ONE       (1 << 20)                   /* full scale of the loop's signals, Q20 */
#define JF_MAX_P     ((MV_JFBK_LEN - 2u) << 12)  /* longest tap, Q12 (the interpolation reads one further) */

/* d samples back (Q12, >= 1; the newest sample is wr - 1), Q20. The JP's interpolation: a 7-bit fraction, the
 * weights summing to 127 / 128 */
static inline int32_t jf_tap(const int16_t *line, uint32_t wr, uint32_t d)
{
    const uint32_t k = d >> 12;
    const int32_t fr = (int32_t)((d >> 5) & 127u);
    return (line[(wr - k) & JF_MASK] * (127 - fr) + line[(wr - k - 1u) & JF_MASK] * fr) >> 2;   /* Q22 -> Q20 */
}

static void jf_render(mv_jfbk_t *f, int32_t *out, uint32_t n)
{
    int16_t *const line = f->line;
    uint32_t wr = f->wr, ph = f->ph, i;
    const uint32_t inc = f->inc, p = f->period;
    const int32_t ht = f->ht, gt = f->gt, kg = MV_JFBK_GLIDE_Q31, ks = MV_JFBK_SERVO_Q16;
    int32_t h = f->h, g = f->g, servo = f->servo;
    for (i = 0; i < n; i++) {
        const int32_t x = (int32_t)(ph >> 11) - JF_ONE;   /* the saw 2 ph - 1, Q20 */
        uint32_t d2;
        int32_t b1, b2, s, u, w;
        h += (int32_t)(((int64_t)(ht - h) * kg) >> 31);
        g += (int32_t)(((int64_t)(gt - g) * kg) >> 31);
        d2 = (uint32_t)(((uint64_t)p * (uint32_t)((1 << 29) + h)) >> 30);   /* P (0.5 + h), Q12 */
        b1 = mv_clamp(2 * jf_tap(line, wr, p), -JF_ONE, JF_ONE);
        b2 = mv_clamp(2 * jf_tap(line, wr, d2), -JF_ONE, JF_ONE);
        s = mv_clamp(((x * JF_SAW_IN) >> 7) + ((b1 * JF_TAP1_IN) >> 7) + (int32_t)(((int64_t)g * b2) >> 30),
                     -JF_ONE, JF_ONE);
        u = mv_clamp(s - (s >> 9) + (servo >> 7), -JF_ONE, JF_ONE);
        servo -= (int32_t)(((int64_t)u * ks) >> 16);      /* Q27: I -= kI u */
        w = (u * JF_LOOP_OUT) >> 6;
        line[wr] = (int16_t)((w + 16) >> 5);              /* Q15 (|w| <= 42/64: no overflow) */
        wr = (wr + 1u) & JF_MASK;
        out[i] = (int32_t)(((int64_t)w * JF_OUT_Q15) >> 20);   /* Q20 x Q15 -> Q15 */
        ph += inc;
    }
    f->wr = wr; f->ph = ph; f->h = h; f->g = g; f->servo = servo;
}

/* ---- the oscillator ---- */
static void jf_clear_line(mv_jfbk_t *f)
{
    uint32_t i;
    for (i = 0; i < MV_JFBK_LEN; i++) f->line[i] = 0;
}

void mv_jfbk_init(mv_jfbk_t *f, int16_t *line)
{
    uint32_t i;
    f->line = line;
    jf_clear_line(f);
    f->mode = 0; f->keyed = 1;
    f->wr = 0; f->ph = 0; f->inc = 0; f->key_inc = 0; f->period = JF_MAX_P;
    f->h = f->g = f->ht = f->gt = 0; f->servo = 0;
    f->snap = 1; f->clear = 0;
    /* the exact loop starts as a JP voice at power-on: period glide at its idle -127, the others at 0 */
    f->xper = -127; f->xh = f->xg = 0; f->xx = 0; f->xI = 0; f->xpos = 0;
    f->xperT = f->xhT = f->xgT = 0; f->xinc = 0;
    for (i = 0; i < 32u; i++) f->hist[i] = 0;
    f->hn = 0;
}

void mv_jfbk_key(mv_jfbk_t *f, uint32_t ph0)
{
    /* every fresh note passes here, whatever its wave. The loop for it is chosen at the next mv_jfbk_set, from its
     * pitch. The 44.1 kHz loop starts each note clean from ph0; the exact loop free-runs, as the JP (a new note only
     * changes its targets) */
    f->ph = ph0;
    f->clear = 1;
    f->keyed = 1;
}

void mv_jfbk_set(mv_jfbk_t *f, uint32_t inc, uint32_t harmonics, uint32_t feedback)
{
    uint32_t c;
    if (harmonics > 127u) harmonics = 127u;
    if (feedback > 127u) feedback = 127u;
    if (inc > JF_MAX_INC) inc = JF_MAX_INC;
    if (inc == 0u) inc = 1u;
    if (f->keyed) {                              /* a new note: the exact loop if its period fits the line */
        const uint8_t mode = inc >= JX_MIN_INC ? 1u : 0u;
        if (mode != f->mode) { jf_clear_line(f); f->xI = 0; f->servo = 0; f->wr = 0; f->mode = mode; }
        f->keyed = 0;
    }
    c = 127u - feedback;
    if (f->mode) {
        /* the JP's targets: period 88200 / f0 x 512 = 2^42 / inc, H 14-bit H/254, FB 14-bit 1 - (1 - FB/127)^2 */
        uint32_t p = mv_udiv64_32((uint64_t)1 << 42, inc);
        if (p > (uint32_t)JX_MAX_PER) p = (uint32_t)JX_MAX_PER;
        f->xperT = (int32_t)p;
        f->xhT = (int32_t)((harmonics * 16384u / 254u) << 9);
        f->xgT = (16383 - (int32_t)(c * c * 16384u / 16129u)) * 512;
        f->xinc = (int32_t)(inc >> 9);           /* the saw's step per loop sample, Q24 per period */
        f->clear = 0;
        return;
    }
    f->inc = inc;
    if (inc != f->key_inc) {                    /* P = 2^32 / inc samples (the divide only when the pitch moves) */
        f->key_inc = inc;
        f->period = inc > 0xFFFFFFFFu / (MV_JFBK_LEN - 2u)
                        ? mv_udiv64_32((uint64_t)1 << 44, inc) : JF_MAX_P;   /* (lowest notes: held at the line) */
        if (f->period > JF_MAX_P) f->period = JF_MAX_P;
    }
    /* H / 254, Q30; g = 51/64 (1 - (1 - FB/127)^2): (127^2 - (127 - FB)^2) / 127^2, x 51 x 2^12 then x 2^12 = Q30 */
    f->ht = (int32_t)(harmonics * (uint32_t)((1u << 30) / 254u));
    f->gt = (int32_t)(((16129u - c * c) * JF_FB_SCALE * 4096u / 16129u) << 12);
    if (f->snap) { f->h = f->ht; f->g = f->gt; f->snap = 0; }
    if (f->clear) {
        jf_clear_line(f);
        f->wr = 0; f->servo = 0; f->clear = 0;
    }
}

void mv_jfbk_render(mv_jfbk_t *f, int32_t *out, uint32_t n)
{
    if (f->mode) jx_render(f, out, n);
    else jf_render(f, out, n);
}
