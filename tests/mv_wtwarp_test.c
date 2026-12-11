/* SPDX-License-Identifier: GPL-3.0-only */
/* WT's WARP (Kris 11 Dec 2026, warp stage 2: mv_osc.h MV_WARP_*). Checks:
 *   AMOUNT 0 (and OFF at any AMOUNT) renders exactly as the plain reader, in the plain, X-MOD and sync renders
 *   each warp's read phase: SYNC's ratio, BEND monotonic with its ends in place (BEND+- meeting at the half), PWM's
 *   squeeze and hold (no jump where the hold starts), ASYM's break at 1/2 (ASYM+- meeting at the half), MIRROR's
 *   second read, the windows' gain
 *   every warp at every AMOUNT and pitch stays within the table's level (+-32768, a little interpolation over)
 *   the mip level: a squeeze of k reads the level whose top harmonic x k stays under fs / 2 (when one does)
 *   the screens' mv_wt_frame_warp is the oscillator's read phase on mv_wt_frame
 *   stage 3: FLIP's point and sign (127 = -plain), QUANT's steps and error
 *   the WARP names (mv_params.h) are MV_WARP_N
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -Ifirmware/src -Ifirmware/gen \
 *      -Ifirmware/hal -o build/unit/mv_wtwarp_test tests/mv_wtwarp_test.c -lm */
#include <stdio.h>
#include <string.h>
#include "mv_fixed.c"
#include "mv_osc.c"
#include "mv_params.h"

#if !MV_WT
#error "needs the wavetables (MV_WT)"
#endif

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)

static mv_osc_t shaped(uint32_t c1, uint32_t inc, uint32_t wm, uint32_t wa)
{
    mv_osc_t o;
    memset(&o, 0, sizeof o);
    o.inc = inc; o.wtb = 0; o.wm = (uint8_t)wm; o.wa = (uint8_t)wa;
    mv_osc_shape(&o, MV_W_WT, c1, 0);
    return o;
}
enum { N = 1024 };
static const uint32_t INC[3] = {10712000u, 42849000u, 342790000u};   /* ~110, 440, 3520 Hz at 44.1 kHz (Q32) */

int main(void)
{
    static int32_t a[N], b[N];
    static int32_t dinc[N];
    static uint32_t rst[N];
    uint32_t m, k, i, amt, ok, pk;
    int32_t g;
    uint32_t q, q2, prev;

    /* the names: as many as the warps */
    CHECK(MV_PARAMS[MV_P_OSC1_WARP].max + 1u == MV_WARP_N && MV_PARAMS[MV_P_OSC2_WARP].max + 1u == MV_WARP_N,
          "WARP names: %u, warps %u", MV_PARAMS[MV_P_OSC1_WARP].max + 1u, (unsigned)MV_WARP_N);
    for (i = 0; i < N; i++) { dinc[i] = (int32_t)((i * 2654435761u) >> 8) - (1 << 23); rst[i] = i % 97u ? MV_NO_RESET : i * 40503u; }

    /* AMOUNT 0, and OFF at any AMOUNT: the plain reader, sample for sample */
    for (m = 0; m < MV_WARP_N; m++)
        for (k = 0; k < 3; k++) {
            const uint32_t wa = m ? 0u : 127u;
            mv_osc_t p = shaped(64, INC[k], 0, 0), w = shaped(64, INC[k], m, wa);
            CHECK(w.wme == 0 && w.tlog2 == p.tlog2, "warp %u amount %u: off", m, wa);
            mv_osc_render(&p, MV_W_WT, a, N); mv_osc_render(&w, MV_W_WT, b, N);
            CHECK(!memcmp(a, b, sizeof a), "warp %u amount %u pitch %u: plain render the same", m, wa, k);
            p = shaped(64, INC[k], 0, 0); w = shaped(64, INC[k], m, wa);
            mv_osc_render_fm(&p, MV_W_WT, a, N, dinc); mv_osc_render_fm(&w, MV_W_WT, b, N, dinc);
            CHECK(!memcmp(a, b, sizeof a), "warp %u: X-MOD render the same", m);
            p = shaped(64, INC[k], 0, 0); w = shaped(64, INC[k], m, wa);
            mv_osc_render_sync(&p, MV_W_WT, a, N, rst); mv_osc_render_sync(&w, MV_W_WT, b, N, rst);
            CHECK(!memcmp(a, b, sizeof a), "warp %u: sync render the same", m);
        }

    /* the read phases */
    {
        mv_osc_t o = shaped(0, INC[0], MV_WARP_SYNC, 127);
        CHECK(o.wk == 16u * 65536u, "SYNC 127: x16 (%u)", o.wk);
        for (ok = 1, i = 0; i < 4096; i++) { const uint32_t ph = i * 1048573u; ok &= warp_q(&o, ph, &g, &q2) == ph * 16u && g == 32768; }
        CHECK(ok, "SYNC: q = frac(16 p), no window");
        o = shaped(0, INC[0], MV_WARP_SYNCW, 127);
        q = warp_q(&o, 0u, &g, &q2);
        CHECK(g <= 2, "SYNC WIN: silent at the cycle's start (%d)", g);
        q = warp_q(&o, 0x80000000u, &g, &q2);
        CHECK(g >= 32760, "SYNC WIN: full at the middle (%d)", g);
        o = shaped(0, INC[0], MV_WARP_SYNCH, 127);
        (void)warp_q(&o, 0x40000000u, &g, &q2);
        CHECK(g == 32768, "SYNC 1/2 WIN: the first half unwindowed");
        (void)warp_q(&o, 0xFFFF0000u, &g, &q2);
        CHECK(g < 100, "SYNC 1/2 WIN: closing at the end (%d)", g);
    }
    for (m = MV_WARP_BENDP; m <= MV_WARP_BENDPM; m++)
        for (amt = 1; amt <= 127; amt += 21) {
            mv_osc_t o = shaped(0, INC[0], m, amt);
            for (ok = 1, prev = 0, i = 1; i < 65536; i++) {
                q = warp_q(&o, i << 16, &g, &q2);
                ok &= q >= prev; prev = q;
            }
            CHECK(ok, "BEND %u amount %u: monotonic", m, amt);
            CHECK(warp_q(&o, 0u, &g, &q2) == 0u && warp_q(&o, 0xFFFFFFFFu, &g, &q2) >= 0xFFFFFF00u, "BEND %u: ends in place", m);
            if (m == MV_WARP_BENDPM)
                CHECK(warp_q(&o, 0x80000000u, &g, &q2) == 0x80000000u && warp_q(&o, 0x7FFFFFFFu, &g, &q2) >= 0x7FFFFF00u,
                      "BEND+-: the halves meet");
            else if (amt > 0)
                CHECK(m == MV_WARP_BENDP ? warp_q(&o, 0x40000000u, &g, &q2) > 0x40000000u : warp_q(&o, 0x40000000u, &g, &q2) < 0x40000000u,
                      "BEND%c: a quarter read %s", m == MV_WARP_BENDP ? '+' : '-', m == MV_WARP_BENDP ? "ahead" : "behind");
        }
    {
        mv_osc_t o = shaped(0, INC[0], MV_WARP_PWM, 127);
        CHECK(o.wq >> 16 == 1311u, "PWM 127: the cycle squeezed to 2 %% (%u)", o.wq >> 16);
        q = warp_q(&o, o.wq - 1u, &g, &q2);
        CHECK(q >= 0xFFFC0000u || q < 0x40000u, "PWM: the squeezed cycle ends at its end (%08x)", q);
        CHECK(warp_q(&o, o.wq, &g, &q2) == 0u && warp_q(&o, 0xF0000000u, &g, &q2) == 0u, "PWM: then held at the start");
        q = warp_q(&o, o.wq / 2u, &g, &q2);
        CHECK(q > 0x7FF00000u && q < 0x80100000u, "PWM: the squeezed cycle's middle (%08x)", q);
    }
    for (m = MV_WARP_ASYMP; m <= MV_WARP_ASYMPM; m++)
        for (amt = 1; amt <= 127; amt += 21) {
            mv_osc_t o = shaped(0, INC[0], m, amt);
            for (ok = 1, prev = 0, i = 1; i < 65536; i++) {
                q = warp_q(&o, i << 16, &g, &q2);
                ok &= q >= prev; prev = q;
            }
            CHECK(ok, "ASYM %u amount %u: monotonic", m, amt);
            if (m != MV_WARP_ASYMPM) {
                q = warp_q(&o, o.wq, &g, &q2);
                CHECK(q == 0x80000000u, "ASYM %u: the break reads the middle (%08x)", m, q);
                CHECK(m == MV_WARP_ASYMP ? o.wq < 0x80000000u : o.wq > 0x80000000u, "ASYM %u: the break's side", m);
            } else {
                CHECK(warp_q(&o, 0x80000000u, &g, &q2) == 0x80000000u, "ASYM+-: the halves meet");
            }
        }
    {
        mv_osc_t o = shaped(0, INC[0], MV_WARP_MIRROR, 64);
        q = warp_q(&o, 0x20000000u, &g, &q2);
        CHECK(q == 0x20000000u && q2 == 0x40000000u, "MIRROR: forward, the second read twice as fast");
        q = warp_q(&o, 0xC0000000u, &g, &q2);
        CHECK(q2 == 0x80000000u, "MIRROR: then back (%08x)", q2);
    }

    /* stage 3 (Kris 11 Dec): FLIP turns the cycle after 1 - a upside down (127: all of it, = -plain); QUANT steps */
    {
        mv_osc_t o = shaped(0, INC[1], MV_WARP_FLIP, 64), p = shaped(0, INC[1], 0, 0);
        (void)warp_q(&o, o.wq - 1u, &g, &q2);
        CHECK(g == 32768, "FLIP: before the point, upright");
        q = warp_q(&o, o.wq, &g, &q2);
        CHECK(g == -32768 && q == o.wq, "FLIP: from the point, upside down, the phase unmoved");
        CHECK(o.wq > 0x7E000000u && o.wq < 0x82000000u, "FLIP 64: the point near the middle (%08x)", o.wq);
        o = shaped(0, INC[1], MV_WARP_FLIP, 127);
        mv_osc_render(&p, MV_W_WT, a, N); mv_osc_render(&o, MV_W_WT, b, N);
        for (ok = 1, i = 0; i < N; i++) ok &= b[i] == -a[i];
        CHECK(ok && o.wq == 0u, "FLIP 127: the whole cycle, exactly -plain");
    }
    {
        const uint32_t LV[3][2] = {{1, 120}, {64, 16}, {127, 2}};   /* AMOUNT -> at least / at most this many levels */
        for (k = 0; k < 3; k++) {
            mv_osc_t o = shaped(0, INC[0], MV_WARP_QUANT, LV[k][0]), p = shaped(0, INC[0], 0, 0);
            int32_t seen[256];
            uint32_t ns = 0, j, worst = 0;
            mv_osc_render(&p, MV_W_WT, a, N); mv_osc_render(&o, MV_W_WT, b, N);
            for (i = 0; i < N; i++) {
                const uint32_t e = (uint32_t)(a[i] > b[i] ? a[i] - b[i] : b[i] - a[i]);
                if (e > worst && a[i] > -32768 && a[i] < 32767) worst = e;
                for (j = 0; j < ns && seen[j] != b[i]; j++) {}
                if (j == ns && ns < 256u) seen[ns++] = b[i];
            }
            CHECK(worst <= (uint32_t)o.wd / 2u + 1u, "QUANT %u: within half a step (%u, step %d)", LV[k][0], worst, o.wd);
            if (k == 0) CHECK(o.wd >= 512 && o.wd < 560, "QUANT 1: ~124 levels (step %d)", o.wd);
            else CHECK(ns <= LV[k][1], "QUANT %u: %u levels used (at most %u)", LV[k][0], ns, LV[k][1]);
        }
        {
            mv_osc_t o = shaped(0, INC[0], MV_WARP_QUANT, 127);
            CHECK(o.wd == 32768 && wt_quant(&o, -20000) == -16384 && wt_quant(&o, 20000) == 16384 &&
                  wt_quant(&o, 40000) == 16384 && wt_quant(&o, -40000) == -16384, "QUANT 127: two levels, +-1/2");
        }
    }

    /* every warp, AMOUNT, pitch: in range; the level steps down with the squeeze */
    for (m = 1; m < MV_WARP_N; m++)
        for (amt = 1; amt <= 127; amt += 42)
            for (k = 0; k < 3; k++) {
                mv_osc_t o = shaped(80, INC[k], m, amt), p = shaped(80, INC[k], 0, 0);
                uint64_t sl;
                mv_osc_t t = o;
                sl = warp_setup(&t);
                mv_osc_render(&o, MV_W_WT, a, N);
                for (pk = 0, i = 0; i < N; i++) { const uint32_t v = (uint32_t)(a[i] < 0 ? -a[i] : a[i]); if (v > pk) pk = v; }
                CHECK(pk <= 33000u, "warp %u amount %u pitch %u: peak %u", m, amt, k, pk);
                CHECK(o.tlog2 <= p.tlog2, "warp %u amount %u pitch %u: level not above the plain one", m, amt, k);
                {   /* the level's top harmonic x the squeeze under fs / 2, unless it is the last level */
                    uint32_t lv = 0;
                    while (MV_WT_LOG2[lv] != o.tlog2 || (lv + 1u < MV_WT_LEVELS && MV_WT_LOG2[lv + 1u] == o.tlog2 &&
                           (uint64_t)MV_WT_HARM[lv] * o.inc * sl > (0x80000000ull << 16))) lv++;
                    CHECK(lv + 1u == MV_WT_LEVELS || (uint64_t)MV_WT_HARM[lv] * o.inc * sl <= (0x80000000ull << 16),
                          "warp %u amount %u pitch %u: level %u under fs/2", m, amt, k, lv);
                }
            }

    /* the screens' picture: the oscillator's read phase on mv_wt_frame */
    for (i = 0; i < 65536; i += 257) {
        CHECK(mv_wt_frame_warp(0, 1, i, MV_WARP_SYNC, 127) == mv_wt_frame(0, 1, (i * 16u) & 0xFFFFu), "picture: SYNC at %u", i);
        CHECK(mv_wt_frame_warp(0, 1, i, MV_WARP_BENDP, 0) == mv_wt_frame(0, 1, i), "picture: AMOUNT 0 at %u", i);
        CHECK(mv_wt_frame_warp(0, 1, i, MV_WARP_FLIP, 127) == -mv_wt_frame(0, 1, i), "picture: FLIP 127 at %u", i);
        {
            const int32_t qv = mv_wt_frame_warp(0, 1, i, MV_WARP_QUANT, 127);
            CHECK(qv == -8192 || qv == 8192, "picture: QUANT 127 two levels at %u (%d)", i, qv);
        }
        CHECK(mv_wt_frame_warp(0, 1, i, MV_WARP_PWM, 127) == (i >= 1311u ? mv_wt_frame(0, 1, 0) : mv_wt_frame_warp(0, 1, i, MV_WARP_PWM, 127)),
              "picture: PWM held at %u", i);
    }

    printf("mv_wtwarp_test: %d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
