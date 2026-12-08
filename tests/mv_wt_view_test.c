/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the OSC pages' whole-TABLE stack's reads (mv_osc.h mv_wt_n, mv_wt_frame, mv_wt_pos; Kris 8 Dec 2026,
 * 1a / 2b): the bank sizes; a wave read at its 64 samples (level 2) and linearly between them, held to the last wave;
 * where a WT oscillator reads its bank (SCAN from 0 to 127 at three pitches, the knob's own law, the top end, LFO1 ->
 * SCAN moving it), MV_WT_NOPOS for another bank or a non-WT wave; and the AUDITION bank followed as mv_wt_draw does.
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -DMV_WT_AUD=1 -Ifirmware/src -Ifirmware/gen \
 *      -o build/unit/mv_wt_view_test tests/mv_wt_view_test.c -lm */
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

static mv_osc_t shaped(uint32_t wave, uint32_t tb, uint32_t c1, int32_t mod, uint32_t inc)
{
    mv_osc_t o;
    memset(&o, 0, sizeof o);
    o.inc = inc;
    o.wtb = (uint8_t)tb;
    mv_osc_shape(&o, wave, c1, mod);
    return o;
}

int main(void)
{
    static const uint32_t INC[3] = {10712000u, 42849000u, 342790000u};   /* ~110, 440, 3520 Hz at 44.1 kHz (Q32) */
    uint32_t b, j, i, c, k;
    int16_t *buf = mv_wt_aud_buf(NULL, NULL);
    CHECK(MV_WT_BANKS >= 2u, "needs two banks to tell them apart");

    for (b = 0; b < MV_WT_BANKS; b++) {
        const uint32_t nf = MV_WT_N[b];
        const int16_t *w0 = MV_WT_TAB + (uint32_t)MV_WT_FIRST[b] * MV_WT_SPF;
        CHECK(mv_wt_n(b) == nf, "bank %u: %u waves, not %u", (unsigned)b, (unsigned)mv_wt_n(b), (unsigned)nf);
        for (j = 0; j < nf; j++) {
            const int16_t *a = w0 + j * MV_WT_SPF + MV_WT_OFF[2];
            for (i = 0; i < 64u; i++) {
                const int32_t mid = (a[i] + a[(i + 1u) & 63u]) >> 2;   /* half-way, Q15 -> Q14 */
                CHECK(mv_wt_frame(b, j, i << 10) == a[i] >> 1, "bank %u wave %u sample %u", (unsigned)b, (unsigned)j, (unsigned)i);
                CHECK(mv_wt_frame(b, j, (i << 10) + 512u) - mid <= 1 && mid - mv_wt_frame(b, j, (i << 10) + 512u) <= 1,
                      "bank %u wave %u: between samples %u and %u", (unsigned)b, (unsigned)j, (unsigned)i, (unsigned)i + 1u);
            }
        }
        CHECK(mv_wt_frame(b, nf + 5u, 4096u) == mv_wt_frame(b, nf - 1u, 4096u), "bank %u: held to the last wave", (unsigned)b);
        for (k = 0; k < 3u; k++)
            for (c = 0; c <= 127u; c++) {
                const mv_osc_t o = shaped(MV_W_WT, b, c, 0, INC[k]);
                const uint32_t p = mv_wt_pos(&o, b), want = c * (nf - 1u) * 256u / 127u;   /* mv_wt_draw's law */
                CHECK(p != MV_WT_NOPOS && p + 1u >= want && p <= want + 1u, "bank %u SCAN %u inc %u: pos %u, want %u",
                      (unsigned)b, (unsigned)c, (unsigned)INC[k], (unsigned)p, (unsigned)want);
            }
        {   const mv_osc_t lo = shaped(MV_W_WT, b, 40, 0, INC[1]), hi = shaped(MV_W_WT, b, 40, 8192, INC[1]);
            CHECK(mv_wt_pos(&hi, b) > mv_wt_pos(&lo, b), "bank %u: LFO1 -> SCAN does not move it", (unsigned)b); }
        {   const mv_osc_t o = shaped(MV_W_WT, b, 64, 0, INC[1]);
            CHECK(mv_wt_pos(&o, (b + 1u) % MV_WT_BANKS) == MV_WT_NOPOS, "bank %u read as another", (unsigned)b); }
    }
    CHECK(mv_wt_n(MV_WT_BANKS + 3u) == MV_WT_N[0], "an unknown bank is the first");
    {   const mv_osc_t o = shaped(MV_W_SAW, 0, 64, 0, INC[1]);
        CHECK(mv_wt_pos(&o, 0) == MV_WT_NOPOS, "SAW read as WT"); }

    /* the AUDITION bank: n, the frames and the position follow it whatever TABLE */
    for (k = 0; k < MV_WT_SPF; k++) { buf[k] = 8192; buf[MV_WT_SPF + k] = -8192; buf[2u * MV_WT_SPF + k] = 0; }
    mv_wt_aud_set(3);
    CHECK(mv_wt_n(0) == 3u && mv_wt_n(1) == 3u, "audition: %u waves", (unsigned)mv_wt_n(0));
    CHECK(mv_wt_frame(1, 0, 777u) == 4096 && mv_wt_frame(1, 1, 777u) == -4096 && mv_wt_frame(1, 2, 777u) == 0, "audition: its waves");
    {   const mv_osc_t o = shaped(MV_W_WT, 1, 127, 0, INC[1]);
        CHECK(mv_wt_pos(&o, 0) == 512u, "audition: SCAN 127 at %u, not wave 2", (unsigned)mv_wt_pos(&o, 0)); }
    mv_wt_aud_set(0);
    CHECK(mv_wt_n(0) == MV_WT_N[0], "audition off: the TABLE again");

    printf("mv_wt_view_test: %d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
