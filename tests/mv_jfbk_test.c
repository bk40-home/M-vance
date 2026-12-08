/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the FEEDBACK OSC (mv_jfbk, firmware/src/mv_osc.c), against the JE-8086 figures the JT-8000's
 * test_jp_feedback.cpp uses (port brief, revised 8 Dec for A4): FEEDBACK 0 is the JP's high-passed saw (HARMONICS
 * nearly inert), the 8 scene-20 cells (fundamental within 6 dB, level change within 1 dB), the held-note behaviour
 * the ear noticed (C3 HARMONICS 127 / FEEDBACK 64 keeps phasing, HARMONICS 64 settles), the hybrid's choice of loop,
 * the lowest notes held at the line, a low (44.1 kHz loop) note starting clean, and knob / pitch thrash staying
 * bounded and repeatable. The exact loop's bit-match with the JT is tools/compare/cmp_jfbk.cpp. Host only. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mv_pitch.c"
#include "mv_osc.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)
#define FS 44100.0
#define PI 3.14159265358979323846
#define LONG_N 88200                            /* 2 s */

/* JE-8086 zero-feedback cycles, harmonics 1..40 (from the JT-8000's test) */
static const double kJeFb0C3Re[40] = {
    6.374076e-02, -3.556060e-02, 1.618023e-02, -9.154028e-04, -8.279440e-03, 1.047448e-02, -7.044777e-03, 1.060373e-03,
    4.099902e-03, -6.166953e-03, 4.758281e-03, -1.205012e-03, -2.341367e-03, 4.074272e-03, -3.367893e-03, 9.208513e-04,
    1.756836e-03, -3.215192e-03, 2.805730e-03, -9.265655e-04, -1.282461e-03, 2.611652e-03, -2.425325e-03, 9.441864e-04,
    9.363015e-04, -2.177602e-03, 2.161734e-03, -9.863196e-04, -6.341776e-04, 1.797031e-03, -1.907893e-03, 9.770312e-04,
    4.214568e-04, -1.497439e-03, 1.684945e-03, -9.332133e-04, -2.920147e-04, 1.293111e-03, -1.532673e-03, 9.163807e-04
};
static const double kJeFb0C3Im[40] = {
    -1.276099e-02, -7.730990e-03, 1.757461e-02, -1.712360e-02, 1.015563e-02, -1.268332e-03, -5.443970e-03, 7.710070e-03,
    -5.618168e-03, 1.134632e-03, 3.073684e-03, -4.968150e-03, 3.989377e-03, -1.085526e-03, -1.961048e-03, 3.539710e-03,
    -3.003500e-03, 8.778225e-04, 1.534798e-03, -2.915956e-03, 2.622538e-03, -9.547982e-04, -1.080163e-03, 2.364202e-03,
    -2.269727e-03, 9.510527e-04, 7.929812e-04, -1.994975e-03, 2.048107e-03, -1.002224e-03, -5.026812e-04, 1.622867e-03,
    -1.777679e-03, 9.442287e-04, 3.610166e-04, -1.396564e-03, 1.611157e-03, -9.305911e-04, -2.242060e-04, 1.195163e-03
};
static const double kJeFb0C5Re[40] = {
    1.176358e-02, 2.146562e-02, 2.065666e-02, 1.796802e-02, 1.484563e-02, 1.170078e-02, 8.628988e-03, 5.618353e-03,
    2.730364e-03, 1.096808e-04, -2.058099e-03, -3.637509e-03, -4.593684e-03, -4.970589e-03, -4.858307e-03, -4.337801e-03,
    -3.492009e-03, -2.406956e-03, -1.200014e-03, -8.542570e-07, 1.067192e-03, 1.915143e-03, 2.496539e-03, 2.794056e-03,
    2.812693e-03, 2.566905e-03, 2.094472e-03, 1.451789e-03, 7.180055e-04, -2.463517e-05, -7.024308e-04, -1.259742e-03,
    -1.659663e-03, -1.877237e-03, -1.903202e-03, -1.741614e-03, -1.419372e-03, -9.786020e-04, -4.738907e-04, 4.108858e-05
};
static const double kJeFb0C5Im[40] = {
    7.823023e-02, 3.301417e-02, 1.535136e-02, 5.775911e-03, -1.651337e-05, -3.693191e-03, -6.034325e-03, -7.374649e-03,
    -7.838511e-03, -7.494362e-03, -6.485566e-03, -5.017610e-03, -3.331519e-03, -1.621521e-03, -2.630290e-05, 1.365541e-03,
    2.481506e-03, 3.253276e-03, 3.635486e-03, 3.619766e-03, 3.254020e-03, 2.617185e-03, 1.806361e-03, 9.085578e-04,
    4.788516e-06, -8.306104e-04, -1.525798e-03, -2.019084e-03, -2.275270e-03, -2.287505e-03, -2.080951e-03, -1.695146e-03,
    -1.180549e-03, -5.887412e-04, 2.284850e-05, 5.953596e-04, 1.072901e-03, 1.412232e-03, 1.590477e-03, 1.603162e-03
};

static int16_t line[MV_JFBK_LEN];
static int32_t va[LONG_N], vb[LONG_N];

static uint32_t inc_of(double hz) { return (uint32_t)llround(hz / FS * 4294967296.0); }

/* a fresh note, in blocks of MV_CTL as the engine renders it */
static void render(int32_t *v, double hz, uint32_t h, uint32_t fb, uint32_t n)
{
    mv_jfbk_t f;
    uint32_t i;
    mv_jfbk_init(&f, line);
    mv_jfbk_key(&f, 0);
    for (i = 0; i < n; i += MV_CTL) {
        mv_jfbk_set(&f, inc_of(hz), h, fb);
        mv_jfbk_render(&f, v + i, n - i < MV_CTL ? n - i : MV_CTL);
    }
}

/* harmonics 1..40 of one 8-cycle Hann window starting at t0 s */
static void harmonics(const int32_t *v, double hz, double t0, double *re, double *im)
{
    const int len = (int)lround(8.0 * FS / hz), s = (int)(t0 * FS);
    double wsum = 0;
    int h, i;
    for (i = 0; i < len; i++) wsum += 0.5 - 0.5 * cos(2 * PI * i / len);
    for (h = 1; h <= 40; h++) {
        double ar = 0, ai = 0;
        for (i = 0; i < len; i++) {
            const double w = 0.5 - 0.5 * cos(2 * PI * i / len), p = 2 * PI * h * hz * i / FS, x = v[s + i] / 32768.0;
            ar += w * x * cos(p); ai -= w * x * sin(p);
        }
        re[h - 1] = 2 * ar / wsum; im[h - 1] = 2 * ai / wsum;
    }
}

/* waveform error after the best circular shift and real gain */
static double shift_gain_error(const double *cr, const double *ci, const double *mr, const double *mi)
{
    double cc = 0, mm = 0, best = 1e30;
    int h, s;
    for (h = 0; h < 40; h++) { cc += cr[h] * cr[h] + ci[h] * ci[h]; mm += mr[h] * mr[h] + mi[h] * mi[h]; }
    for (s = 0; s < 4096; s++) {
        double dot = 0, g, e2;
        for (h = 1; h <= 40; h++) {
            const double a = -2 * PI * h * s / 4096.0;
            const double sr = mr[h - 1] * cos(a) - mi[h - 1] * sin(a), si = mr[h - 1] * sin(a) + mi[h - 1] * cos(a);
            dot += sr * cr[h - 1] + si * ci[h - 1];
        }
        g = dot / mm;
        e2 = cc - 2 * g * dot + g * g * mm;
        if (e2 < best) best = e2;
    }
    return sqrt(fmax(best, 0) / cc);
}

static double rms(const int32_t *v, int a, int b)
{
    double e = 0;
    int i;
    for (i = a; i < b; i++) e += (double)v[i] * v[i];
    return sqrt(e / (b - a));
}

int main(void)
{
    const double c2 = 65.40639, c3 = 130.8128, c5 = 523.2511;
    uint32_t i;
    /* 1. FEEDBACK 0 */
    {
        static const double *const re_[2] = {kJeFb0C3Re, kJeFb0C5Re}, *const im_[2] = {kJeFb0C3Im, kJeFb0C5Im};
        const double hz[2] = {130.8132, 523.2511};
        int k;
        for (k = 0; k < 2; k++) {
            double mr[40], mi[40], e;
            render(va, hz[k], 0, 0, 44100);
            harmonics(va, hz[k], 0.6, mr, mi);
            e = shift_gain_error(re_[k], im_[k], mr, mi);
            printf("jfbk fb 0 at %.1f Hz: waveform error vs the JE %.3f\n", hz[k], e);
            CHECK(e < 0.15, "fb 0 error %.3f", e);
        }
        /* the JP's FEEDBACK 0 target is one LSB below zero: HARMONICS leaks in at about 1/128, far below hearing */
        {
            double e = 0, d = 0;
            render(va, c3, 20, 0, 44100);
            render(vb, c3, 110, 0, 44100);
            for (i = 22050; i < 44100; i++) { e += (double)va[i] * va[i]; d += ((double)va[i] - vb[i]) * ((double)va[i] - vb[i]); }
            CHECK(10 * log10(d / e + 1e-30) < -30, "HARMONICS at FEEDBACK 0: %.1f dB", 10 * log10(d / e + 1e-30));
        }
    }
    /* 2. the 8 scene-20 cells */
    {
        const struct { double hz; uint32_t h, fb; double f0, lvl; } cell[8] = {
            {c3, 16, 80, -16.0, 5.0}, {c3, 32, 80, -14.7, 5.4}, {c3, 16, 127, -21.2, 6.0}, {c3, 127, 127, -6.2, 6.3},
            {c5, 64, 64, -10.2, 3.2}, {c5, 32, 80, -11.6, 3.5}, {c5, 127, 80, 0.0, 5.2}, {c2, 16, 80, -15.8, 7.0}};
        const int a = (int)(1.2 * FS), b = (int)(1.9 * FS);
        int k, h;
        for (k = 0; k < 8; k++) {
            double re[40], im[40], best = 0, f0, lvl;
            render(va, cell[k].hz, cell[k].h, cell[k].fb, LONG_N);
            render(vb, cell[k].hz, 0, 0, LONG_N);
            harmonics(va, cell[k].hz, 1.2, re, im);
            for (h = 0; h < 32; h++) best = fmax(best, hypot(re[h], im[h]));
            f0 = 20 * log10(hypot(re[0], im[0]) / best + 1e-12);
            lvl = 20 * log10(rms(va, a, b) / rms(vb, a, b));
            printf("jfbk %5.1f Hz H %3u FB %3u: fundamental %6.1f dB (JE %6.1f), level %+.2f dB (JE %+.1f)\n",
                   cell[k].hz, cell[k].h, cell[k].fb, f0, cell[k].f0, lvl, cell[k].lvl);
            /* H127 FB127 phases (its harmonics move 4-5 dB from moment to moment, in the JE too): +-8 dB there */
            CHECK(fabs(f0 - cell[k].f0) < (cell[k].h == 127 && cell[k].fb == 127 ? 8.0 : 6.0), "cell %d fundamental", k);
            CHECK(fabs(lvl - cell[k].lvl) < 1.0, "cell %d level", k);
        }
    }
    /* 3. the hybrid: a note whose period fits the line plays the exact loop; below, the 44.1 kHz loop, held at the
     *    line's end at the very bottom; a 44.1 kHz-loop note starts clean */
    {
        mv_jfbk_t f;
        int32_t o[64], first[2048];
        mv_jfbk_init(&f, line);
        mv_jfbk_set(&f, inc_of(10.0), 64, 100);
        CHECK(f.period == (MV_JFBK_LEN - 2u) << 12, "low note: P %u", f.period >> 12);
        mv_jfbk_set(&f, inc_of(441.0), 64, 100);
        CHECK(labs((long)f.period - (100 << 12)) < 8, "441 Hz: P %.3f", f.period / 4096.0);
        mv_jfbk_key(&f, 0); mv_jfbk_set(&f, inc_of(c3), 64, 100);
        CHECK(f.mode == 1, "C3 should play the exact loop");
        mv_jfbk_key(&f, 0); mv_jfbk_set(&f, inc_of(60.0), 64, 100);
        CHECK(f.mode == (88200.0 / 60.0 <= MV_JFBK_LEN - 2 ? 1 : 0), "60 Hz loop choice");
        mv_jfbk_key(&f, 0);
        for (i = 0; i < 2048; i += 64) { mv_jfbk_set(&f, inc_of(40.0), 64, 100); mv_jfbk_render(&f, first + i, 64); }
        mv_jfbk_key(&f, 0);
        for (i = 0; i < 2048; i += 64) {
            mv_jfbk_set(&f, inc_of(40.0), 64, 100);
            mv_jfbk_render(&f, o, 64);
            if (memcmp(o, first + i, sizeof o)) break;
        }
        CHECK(i == 2048, "second note differs from the first at frame %u", i);
    }
    /* 4. thrash: bounded and repeatable */
    {
        int pass;
        for (pass = 0; pass < 2; pass++) {
            mv_jfbk_t f;
            uint32_t rng = 7, inc = inc_of(c3), h = 0, fb = 0;
            int32_t peak = 0;
            mv_jfbk_init(&f, line);
            for (i = 0; i + 16 <= LONG_N; i += 16) {
                uint32_t k;
                rng = rng * 1664525u + 1013904223u;
                if ((rng & 3u) == 0) inc = rng >> (rng >> 29);
                if ((rng & 3u) == 1) h = (rng >> 8) & 255u;
                if ((rng & 3u) == 2) fb = (rng >> 8) & 255u;
                if ((rng & 63u) == 3) mv_jfbk_key(&f, rng);
                mv_jfbk_set(&f, inc, h, fb);
                mv_jfbk_render(&f, (pass ? vb : va) + i, 16);
                for (k = 0; k < 16; k++) { int32_t m = abs((pass ? vb : va)[i + k]); if (m > peak) peak = m; }
            }
            CHECK(peak <= 3 * 32768, "thrash peak %d", (int)peak);   /* the oscillators' Q15 bound (+-3 x) */
        }
        CHECK(!memcmp(va, vb, (LONG_N / 16 * 16) * sizeof *va), "thrash not repeatable");
    }
    /* 5. held C3, 3.0-5.9 s: HARMONICS 127 / FEEDBACK 64 keeps phasing, HARMONICS 64 settles, as the JE's own
     *    oscillator (3.82 dB and 0.04 dB). Movement = median over harmonics 1..20 of their spread in dB over time */
    {
        static int32_t held[264600];             /* 6 s at 44.1 kHz */
        const uint32_t hs[2] = {127, 64};
        double mv[2];
        int k;
        for (k = 0; k < 2; k++) {
            double lv[29][20], sd[20], t;
            int r = 0, h, j;
            render(held, c3, hs[k], 64, (uint32_t)(6.0 * FS));
            for (t = 3.0; r < 29; t += 0.1, r++) {
                double re[40], im[40];
                harmonics(held, c3, t, re, im);
                for (h = 0; h < 20; h++) lv[r][h] = 20 * log10(hypot(re[h], im[h]) + 1e-12);
            }
            for (h = 0; h < 20; h++) {
                double m = 0, q = 0;
                for (j = 0; j < 29; j++) m += lv[j][h];
                m /= 29;
                for (j = 0; j < 29; j++) q += (lv[j][h] - m) * (lv[j][h] - m);
                sd[h] = sqrt(q / 29);
            }
            for (h = 1; h < 20; h++) { double x = sd[h]; j = h - 1; while (j >= 0 && sd[j] > x) { sd[j + 1] = sd[j]; j--; } sd[j + 1] = x; }
            mv[k] = 0.5 * (sd[9] + sd[10]);
        }
        printf("jfbk held C3 FB 64: H 127 movement %.2f dB (JE 3.82), H 64 movement %.2f dB (JE 0.04)\n", mv[0], mv[1]);
        CHECK(mv[0] > 1.0, "H127 FB64 should keep phasing: %.2f dB", mv[0]);
        CHECK(mv[1] < 0.3, "H64 FB64 should settle: %.2f dB", mv[1]);
    }
    printf("mv_jfbk_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
