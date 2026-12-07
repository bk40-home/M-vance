/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the wavetable AUDITION bank (mv_osc.h mv_wt_aud_*, MV_WT_AUD; Kris 7 Dec 2026: wavetables A2). With a
 * factory bank's waves copied into the audition bank, a WT oscillator on the OTHER TABLE must render and draw exactly
 * what that factory bank does (every SCAN step, three pitches, through a SCAN sweep); set(0), set(1) and set(MAX+1)
 * turn it off (the TABLE plays again); a 2-wave audition plays its own two waves.
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -DMV_WT_AUD=1 -Ifirmware/src -Ifirmware/gen -o build/unit/mv_wt_aud_test tests/mv_wt_aud_test.c -lm */
#include <stdio.h>
#include <string.h>
#include "mv_fixed.c"
#include "mv_osc.c"

#if !MV_WT || !MV_WT_AUD
#error "build with -DMV_WT_AUD=1 (and the wavetables, MV_WT)"
#endif

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)
#define N 512u

/* render n frames of WT, bank `tb`, SCAN c1, step inc, from phase 0 */
static void play(uint32_t tb, uint32_t c1, uint32_t inc, int32_t *out)
{
    mv_osc_t o;
    memset(&o, 0, sizeof o);
    o.inc = inc;
    o.wtb = (uint8_t)tb;
    mv_osc_shape(&o, MV_W_WT, c1, 0);
    mv_osc_render(&o, MV_W_WT, out, N);
}

int main(void)
{
    static int32_t a[N], b[N];
    static const uint32_t INC[3] = {10712000u, 42849000u, 342790000u};   /* ~110, 440, 3520 Hz at 44.1 kHz (Q32) */
    uint32_t spf = 0, max = 0, c, k, ph;
    int16_t *buf = mv_wt_aud_buf(&spf, &max);
    const uint32_t src = MV_WT_BANKS - 1u, other = 0u;   /* the audition copies the last bank; the osc's TABLE: the first */
    CHECK(spf == MV_WT_SPF && max == MV_WT_AUD_MAX, "layout: spf %u max %u", (unsigned)spf, (unsigned)max);
    CHECK(MV_WT_BANKS >= 2u, "needs two factory banks to tell them apart");

    /* off at start: TABLE plays */
    play(other, 64, INC[1], a);
    memset(b, 0, sizeof b);
    {   mv_osc_t o; memset(&o, 0, sizeof o); o.inc = INC[1]; o.wtb = (uint8_t)other;
        mv_osc_shape(&o, MV_W_WT, 64, 0); mv_osc_render(&o, MV_W_WT, b, N); }
    CHECK(!memcmp(a, b, sizeof a), "off: not deterministic");

    /* the last factory bank into the audition bank */
    memcpy(buf, MV_WT_TAB + (uint32_t)MV_WT_FIRST[src] * MV_WT_SPF, (size_t)MV_WT_N[src] * MV_WT_SPF * sizeof *buf);
    for (k = 0; k < 3u; k++)
        for (c = 0; c <= 127u; c++) {
            mv_wt_aud_set(0);
            play(src, c, INC[k], a);                    /* the factory bank itself, audition off */
            mv_wt_aud_set(MV_WT_N[src]);
            play(other, c, INC[k], b);                  /* the OTHER table, the audition (= that bank) playing */
            CHECK(!memcmp(a, b, sizeof a), "render: SCAN %u, inc %u differs", (unsigned)c, (unsigned)INC[k]);
        }
    for (c = 0; c <= 127u; c += 9u)
        for (ph = 0; ph < 65536u; ph += 997u) {
            int32_t want, got;
            mv_wt_aud_set(0);
            want = mv_wt_draw(src, c, ph);
            mv_wt_aud_set(MV_WT_N[src]);
            got = mv_wt_draw(other, c, ph);
            CHECK(got == want, "draw: SCAN %u ph %u", (unsigned)c, (unsigned)ph);
        }

    /* off again three ways: the first TABLE sounds like itself, not like the audition */
    {   static const uint32_t OFF[3] = {0u, 1u, MV_WT_AUD_MAX + 1u};
        for (k = 0; k < 3u; k++) {
            mv_wt_aud_set(MV_WT_N[src]);
            play(other, 100, INC[1], b);                /* (on: the audition) */
            mv_wt_aud_set(OFF[k]);
            play(other, 100, INC[1], a);
            CHECK(memcmp(a, b, sizeof a) != 0, "set(%u) did not turn it off", (unsigned)OFF[k]);
            play(src, 100, INC[1], b);
            CHECK(memcmp(a, b, sizeof a) != 0, "set(%u): TABLE 0 still plays bank %u", (unsigned)OFF[k], (unsigned)src);
        } }

    /* a 2-wave audition: SCAN 0 is wave 0, SCAN 127 wave 1 (a constant wave each: +8192 then -8192, every level) */
    for (k = 0; k < MV_WT_SPF; k++) { buf[k] = 8192; buf[MV_WT_SPF + k] = -8192; }
    mv_wt_aud_set(2);
    play(other, 0, INC[0], a);
    play(other, 127, INC[0], b);
    CHECK(a[N / 2] > 0 && b[N / 2] < 0, "2 waves: SCAN 0 gives %ld, 127 gives %ld", (long)a[N / 2], (long)b[N / 2]);
    CHECK(mv_wt_draw(other, 0, 1000) > 0 && mv_wt_draw(other, 127, 1000) < 0, "2 waves: the picture");
    mv_wt_aud_set(0);

    printf("mv_wt_aud_test: %d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
