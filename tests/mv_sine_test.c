/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the SINE wave (OSC1 7 / OSC2 4, JT-80x0's own; Kris 2 Dec 2026): mv_osc_render MV_W_SINE at 110, 440 and
 * 3520 Hz: full scale (+-32767), DC and every harmonic (2..9) more than 100 dB under the fundamental (the rounded linear
 * read); under hard sync (reset each frame-block) it still renders (no out-of-range table read). Then the wavetables
 * (MV_W_WT, the WT block in main).
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Ifirmware/src -Ifirmware/gen -o build/mv_sine_test tests/mv_sine_test.c -lm */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "mv_fixed.c"
#include "mv_osc.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)
#define FS 44100.0
#define LEN 44100u
static int32_t y[LEN];

int main(void)
{
    static const double F[3] = {110, 440, 3520};
    uint32_t k, i;
    for (k = 0; k < 3u; k++) {
        mv_osc_t o = {0};
        double h1 = 0, worst = 0;
        uint32_t h;
        int32_t mx = 0, mn = 0;
        o.inc = (uint32_t)(F[k] / FS * 4294967296.0 + 0.5);
        mv_osc_shape(&o, MV_W_SINE, 0, 0);
        for (i = 0; i < LEN; i += 16u) mv_osc_render(&o, MV_W_SINE, y + i, LEN - i < 16u ? LEN - i : 16u);
        for (i = 0; i < LEN; i++) { if (y[i] > mx) mx = y[i]; if (y[i] < mn) mn = y[i]; }
        /* the harmonics 2..9 below fs/2 and DC, each against the fundamental (Hann window, whole cycles in 1 s) */
        for (h = 0; h <= 9u; h++) {
            double re = 0, im = 0, a;
            if (h * F[k] >= FS / 2) break;
            for (i = 0; i < LEN; i++) {
                const double w = 0.5 - 0.5 * cos(2 * 3.14159265358979 * i / LEN), t = 2 * 3.14159265358979 * h * F[k] * i / FS;
                re += y[i] * w * cos(t); im += y[i] * w * sin(t);
            }
            a = sqrt(re * re + im * im) * (h ? 1.0 : 2.0);   /* (DC: one bin, not two halves) */
            if (h == 1u) h1 = a;
            else if (a > worst) worst = a;
        }
        worst = 20 * log10(worst / h1 + 1e-30);
        printf("SINE %6.0f Hz: peaks %+d %+d, worst of DC and harmonics 2..9 %.1f dB\n", F[k], (int)mx, (int)mn, worst);
        CHECK(mx >= 32700 && mx <= 32767 && mn <= -32700 && mn >= -32767, "%.0f Hz: peaks %d %d", F[k], (int)mx, (int)mn);
        CHECK(worst < -100, "%.0f Hz: %.1f dB", F[k], worst);
    }
    {   /* hard sync: the phase restarts mid-block; just no fault and in range */
        mv_osc_t o = {0};
        uint32_t rst[16];
        o.inc = 100000000u;
        for (i = 0; i < 16u; i++) rst[i] = i % 5u == 0u ? 0x12345678u * i : MV_NO_RESET;
        mv_osc_render_sync(&o, MV_W_SINE, y, 16u, rst);
        for (i = 0; i < 16u; i++) CHECK(y[i] >= -32767 && y[i] <= 32767, "sync frame %u: %d", (unsigned)i, (int)y[i]);
    }
#if MV_WT
    {   /* the wavetables: each bank from 55 Hz to 7 kHz at SCAN 0 / 63 / 127 stays in range; the level read keeps its top
         * harmonic under fs/2 (but the last, 2 harmonics, from 11 kHz: tools/gen_wt.py checks the levels' own spectra);
         * SCAN changes the wave (where the bank's first and last waves differ at that level: two captured cycles of one
         * analog wave can be the same within 1 % at the top levels; Kris 8 Dec, the ESW factory list) */
        static const double WF[5] = {55, 440, 1760, 7040, 10000};
        static int32_t z[LEN];
        uint32_t bank, fi, sc;
        for (bank = 0; bank < MV_WT_BANKS; bank++)
            for (fi = 0; fi < 5u; fi++) {
                double rms0 = 0, diff = 0, t0 = 0, td = 0;
                uint32_t lv = 0;
                for (sc = 0; sc <= 127u; sc = sc == 0u ? 63u : sc == 63u ? 127u : 128u) {
                    mv_osc_t o = {0};
                    o.inc = (uint32_t)(WF[fi] / FS * 4294967296.0 + 0.5);
                    o.wtb = (uint8_t)bank;
                    mv_osc_shape(&o, MV_W_WT, sc, 0);
                    for (lv = 0; lv < MV_WT_LEVELS; lv++)   /* the level's offset: which one was taken */
                        if (o.ta == MV_WT_TAB + (o.ta - MV_WT_TAB) / MV_WT_SPF * MV_WT_SPF + MV_WT_OFF[lv]) break;
                    CHECK(lv < MV_WT_LEVELS, "WT %u: level found", (unsigned)bank + 1u);
                    if (lv < MV_WT_LEVELS - 1u)
                        CHECK(MV_WT_HARM[lv] * WF[fi] <= FS / 2, "WT %u %.0f Hz: level %u keeps harmonic %u (%.0f Hz)",
                              (unsigned)bank + 1u, WF[fi], (unsigned)lv, MV_WT_HARM[lv], MV_WT_HARM[lv] * WF[fi]);
                    for (i = 0; i < LEN; i += 16u) mv_osc_render(&o, MV_W_WT, y + i, LEN - i < 16u ? LEN - i : 16u);
                    for (i = 0; i < LEN; i++) if (y[i] < -32768 || y[i] > 32767) { CHECK(0, "WT range %d", (int)y[i]); break; }
                    if (sc == 0u) { memcpy(z, y, sizeof z); for (i = 0; i < LEN; i++) rms0 += (double)y[i] * y[i]; }
                    if (sc == 127u) for (i = 0; i < LEN; i++) diff += (double)(y[i] - z[i]) * (y[i] - z[i]);
                    if (sc == 127u || fi == 0u) printf("WT %u %5.0f Hz SCAN %3u: level %u (top harmonic %3u)\n",
                                                       (unsigned)bank + 1u, WF[fi], (unsigned)sc, (unsigned)lv, MV_WT_HARM[lv]);
                }
                if (lv < MV_WT_LEVELS) {            /* the tables themselves at SCAN 127's level: first vs last wave */
                    const int16_t *a = MV_WT_TAB + (uint32_t)MV_WT_FIRST[bank] * MV_WT_SPF + MV_WT_OFF[lv];
                    const int16_t *b = a + (MV_WT_N[bank] - 1u) * MV_WT_SPF;
                    for (i = 0; i < (1u << MV_WT_LOG2[lv]); i++) { t0 += (double)a[i] * a[i]; td += (double)(b[i] - a[i]) * (b[i] - a[i]); }
                }
                if (t0 > 0 && td / t0 > 0.02)       /* (they differ: so must what plays) */
                    CHECK(diff / rms0 > 0.01, "WT %u %.0f Hz: SCAN 0 and 127 the same", (unsigned)bank + 1u, WF[fi]);
            }
    }
#endif
    printf("mv_sine_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
