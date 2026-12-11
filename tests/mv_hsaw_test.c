/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of HYPERSAW (OSC1 10, JT-80x0's own; Kris 11 Dec 2026): mv_hsaw_*, the Virus TI's HyperSaw as measured
 * on OsTIrus (claude/jt80x0-hypersaw-stage1-results-2026-12-11.md; tables tools/gen_hsaw.py).
 *   1. Layout: mv_hsaw_layout against the same law in double, every SPREAD x DENSITY: cents <= 0.01, gain <= 3 LSB;
 *      the counts at the knots (1..9 saws) and the measured anchors (Spread 64 / 127 outer saws, 1/sqrt(N) levels).
 *   2. Steps: each saw's step is the note's x 2^(cents / 1200) to 1e-6, and rinc = 2^48 / inc to 1e-5.
 *   3. Block size: 16-frame blocks and 7 / 64-frame blocks render the same samples (the 3-frame carry).
 *   4. Level and DC: one saw (DENSITY 0) has a full saw's RMS (+-0.1 dB); nine (DENSITY 127, many keys) the same power
 *      (+-1 dB); |mean| < 0.5 % of full scale (a BLEP leaves a pitch-dependent DC of this order: -52 dB).
 *   5. Band limiting: one saw at 523 / 1661 / 3521 Hz, power off the harmonics (below 20 kHz) at least 8 dB under
 *      a 2-point polyBLEP saw's at 1661 / 3521 Hz and 25 dB under the naive saw's.
 *   6. SUB: 127 is all square (no saw left), 64 keeps the power (equal-power crossfade, +-1 dB).
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -Ifirmware/src -Ifirmware/gen \
 *      -o build/mv_hsaw_test tests/mv_hsaw_test.c -lm */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "mv_fixed.c"
#include "mv_osc.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)
#define FS 44100.0
#define NFFT 65536u
#define PI 3.14159265358979323846
static int32_t y[NFFT];
static double re[NFFT], im[NFFT];

static uint32_t inc_of(double f) { return (uint32_t)(f / FS * 4294967296.0 + 0.5); }

/* ---- 1. the law in double, from the same tables ---- */
static unsigned layout_ref(unsigned s, unsigned d, double *c, double *g)
{
    static const unsigned K[9] = {0, 32, 64, 80, 96, 104, 112, 120, 127};
    unsigned j = 0, k = 0, i, nf, a, b, L;
    double t, x0, sp, gg, st = MV_HSAW_STEP_Q16[s] / 65536.0, f;
    while (j + 2 < MV_HSAW_NDENS && MV_HSAW_DENS[j + 1].raw <= d) j++;
    t = (double)(d - MV_HSAW_DENS[j].raw) / (MV_HSAW_DENS[j + 1].raw - MV_HSAW_DENS[j].raw);
    x0 = (MV_HSAW_DENS[j].x0 + (MV_HSAW_DENS[j + 1].x0 - MV_HSAW_DENS[j].x0) * t) / 65536.0;
    sp = (MV_HSAW_DENS[j].sp + (MV_HSAW_DENS[j + 1].sp - MV_HSAW_DENS[j].sp) * t) / 65536.0;
    gg = MV_HSAW_DENS[j].g + (MV_HSAW_DENS[j + 1].g - MV_HSAW_DENS[j].g) * t;
    while (k + 1 < 9 && K[k + 1] <= d) k++;
    nf = k + 1;
    for (i = 0; i < nf; i++) { c[i] = (x0 + i * sp) * st; g[i] = gg; }
    if (nf < 9) {
        a = K[k]; b = K[k + 1]; L = b - a < 8 ? 8 : b - a;
        f = (d - a + (L == 32 ? 0.2 : L == 16 ? 0.5 : 0.8)) / L;
        if (f > 1) f = 1;
        c[nf] = (x0 + nf * sp) * st; g[nf] = gg * f;
        return nf + 1;
    }
    return nf;
}

static void test_layout(void)
{
    unsigned s, d, i, n, worst_n = 0;
    double wc = 0, wg = 0;
    int32_t c[9], g[9];
    double rc[9], rg[9];
    for (s = 0; s < 128; s++)
        for (d = 0; d < 128; d++) {
            n = mv_hsaw_layout(s, d, c, g);
            if (n != layout_ref(s, d, rc, rg)) { worst_n++; continue; }
            for (i = 0; i < n; i++) {
                const double ec = fabs(c[i] / 65536.0 - rc[i]), eg = fabs(g[i] - rg[i]);
                if (ec > wc) wc = ec;
                if (eg > wg) wg = eg;
            }
        }
    CHECK(worst_n == 0, "saw counts differ at %u settings", worst_n);
    CHECK(wc <= 0.01, "cents: worst %.4f", wc);
    CHECK(wg <= 3.0, "gain: worst %.1f LSB", wg);
    printf("layout: worst cents %.4f, gain %.1f LSB over 128 x 128 settings\n", wc, wg);
    {   /* the knots and the measured anchors */
        static const unsigned K[9] = {0, 32, 64, 80, 96, 104, 112, 120, 127};
        for (i = 0; i < 9; i++) {
            n = mv_hsaw_layout(64, K[i], c, g);
            CHECK(n == i + 1 || (n == i + 2 && g[n - 1] < g[0] / 8), "knot %u: %u saws", K[i], n);
            CHECK(fabs(20 * log10(g[0] / 32768.0) + 10 * log10(i + 1.0)) < 0.25, "knot %u: level %.2f dB vs 1/sqrt(%u)",
                  K[i], 20 * log10(g[0] / 32768.0), i + 1);
        }
        n = mv_hsaw_layout(64, 127, c, g);
        CHECK(n == 9 && fabs(c[0] / 65536.0 + 14.0) < 0.1 && fabs(c[8] / 65536.0 - 14.0) < 0.1, "Spread 64: %.2f .. %.2f",
              c[0] / 65536.0, c[8] / 65536.0);
        n = mv_hsaw_layout(127, 127, c, g);
        CHECK(fabs(c[0] / 65536.0 + 137.5) < 0.5 && fabs(c[8] / 65536.0 - 137.5) < 0.5, "Spread 127: %.2f .. %.2f",
              c[0] / 65536.0, c[8] / 65536.0);
    }
}

/* ---- 2. steps ---- */
static void test_steps(void)
{
    static const unsigned S[4] = {0, 64, 100, 127}, D[4] = {0, 50, 100, 127};
    static const double F[3] = {27.5, 440.0, 4186.0};
    unsigned a, b, f, i, n;
    double wr = 0, wi = 0;
    for (a = 0; a < 4; a++)
        for (b = 0; b < 4; b++)
            for (f = 0; f < 3; f++) {
                mv_hsaw_t h;
                int32_t c[9], g[9];
                memset(&h, 0, sizeof h);
                mv_hsaw_set(&h, inc_of(F[f]), S[a], D[b], 0);
                n = mv_hsaw_layout(S[a], D[b], c, g);
                for (i = 0; i < n; i++) {
                    const double want = inc_of(F[f]) * pow(2.0, c[i] / 65536.0 / 1200.0);
                    const double er = fabs(h.inc[i] / want - 1), ei = fabs(h.rinc[i] / (281474976710656.0 / h.inc[i]) - 1);
                    if (er > wr) wr = er;
                    if (ei > wi) wi = ei;
                }
            }
    CHECK(wr < 1e-6, "steps: worst ratio error %.2e", wr);
    CHECK(wi < 1e-5, "rinc: worst error %.2e", wi);
    printf("steps: worst ratio error %.2e, rinc %.2e\n", wr, wi);
}

/* ---- render helpers ---- */
static void render(mv_hsaw_t *h, double f, unsigned s, unsigned d, unsigned v, uint32_t n, uint32_t blk)
{
    uint32_t i;
    for (i = 0; i < n; i += blk) {
        const uint32_t m = n - i < blk ? n - i : blk;
        mv_hsaw_set(h, inc_of(f), s, d, v);
        mv_hsaw_render(h, y + i, m);
    }
}
static void fresh(mv_hsaw_t *h, uint32_t seed)
{
    mv_hsaw_init(h, seed);
    mv_hsaw_key(h);
}

static void test_blocks(void)
{
    static int32_t a[8192];
    mv_hsaw_t h;
    uint32_t i, bad = 0;
    fresh(&h, 12345u); render(&h, 1661.0, 100, 110, 0, 8192, 16); memcpy(a, y, sizeof a);
    fresh(&h, 12345u); render(&h, 1661.0, 100, 110, 0, 8192, 7);
    for (i = 0; i < 8192; i++) bad += a[i] != y[i];
    fresh(&h, 12345u); render(&h, 1661.0, 100, 110, 0, 8192, 64);
    for (i = 0; i < 8192; i++) bad += a[i] != y[i];
    fresh(&h, 999u); render(&h, 220.0, 64, 127, 90, 8192, 16); memcpy(a, y, sizeof a);
    fresh(&h, 999u); render(&h, 220.0, 64, 127, 90, 8192, 5);
    for (i = 0; i < 8192; i++) bad += a[i] != y[i];
    CHECK(bad == 0, "block size changes %u samples", bad);
}

static double rms(uint32_t a, uint32_t n)
{
    double s = 0;
    uint32_t i;
    for (i = a; i < a + n; i++) s += (double)y[i] * y[i];
    return sqrt(s / n);
}
static double mean(uint32_t a, uint32_t n)
{
    double s = 0;
    uint32_t i;
    for (i = a; i < a + n; i++) s += y[i];
    return s / n;
}

static void test_level(void)
{
    const double full = 32768.0 / sqrt(3.0);
    double p = 0, m;
    mv_hsaw_t h;
    uint32_t k;
    fresh(&h, 1u); render(&h, 110.25, 64, 0, 0, 44100, 16);
    CHECK(fabs(20 * log10(rms(100, 44000) / full)) < 0.1, "one saw: %.2f dB re a full saw", 20 * log10(rms(100, 44000) / full));
    m = mean(100, 44000);
    CHECK(fabs(m) < 164, "one saw: mean %.1f", m);
    for (k = 0; k < 16; k++) {                  /* nine saws: random phases, so the power averaged over keys */
        fresh(&h, 7u + k * 7919u); render(&h, 110.25, 64, 127, 0, 44100, 16);
        p += rms(100, 44000) * rms(100, 44000) / 16;
        m = mean(100, 44000);
        CHECK(fabs(m) < 164, "nine saws: mean %.1f", m);
    }
    CHECK(fabs(10 * log10(p / (full * full))) < 1.0, "nine saws: %.2f dB re a full saw", 10 * log10(p / (full * full)));
    printf("level: nine saws %.2f dB re one\n", 10 * log10(p / (full * full)));
}

/* ---- 5. aliasing: non-harmonic power below 20 kHz re the harmonics (Blackman window, NFFT) ---- */
static void fft(double *xr, double *xi, unsigned n)
{
    unsigned i, j = 0, len, k;
    for (i = 1; i < n; i++) {
        unsigned bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { double t = xr[i]; xr[i] = xr[j]; xr[j] = t; t = xi[i]; xi[i] = xi[j]; xi[j] = t; }
    }
    for (len = 2; len <= n; len <<= 1) {
        const double ang = -2 * PI / len;
        for (i = 0; i < n; i += len)
            for (k = 0; k < len / 2; k++) {
                const double wr = cos(ang * k), wi = sin(ang * k);
                const double ur = xr[i + k], ui = xi[i + k];
                const double vr = xr[i + k + len / 2] * wr - xi[i + k + len / 2] * wi;
                const double vi = xr[i + k + len / 2] * wi + xi[i + k + len / 2] * wr;
                xr[i + k] = ur + vr; xi[i + k] = ui + vi;
                xr[i + k + len / 2] = ur - vr; xi[i + k + len / 2] = ui - vi;
            }
    }
}
static double alias_db(const double *x, double f0)
{
    unsigned i;
    double ph = 0, pa = 0;
    for (i = 0; i < NFFT; i++) {
        const double w = 0.42 - 0.5 * cos(2 * PI * i / (NFFT - 1)) + 0.08 * cos(4 * PI * i / (NFFT - 1));
        re[i] = x[i] * w; im[i] = 0;
    }
    fft(re, im, NFFT);
    for (i = 1; i < NFFT / 2; i++) {
        const double f = i * FS / NFFT, p = re[i] * re[i] + im[i] * im[i];
        const double k = floor(f / f0 + 0.5);
        if (f > 20000) break;
        if (k >= 1 && fabs(f - k * f0) < 8) ph += p; else pa += p;
    }
    return 10 * log10(pa / ph);
}
static double pblep(double t, double dt)
{
    double x;
    if (t < dt) { x = t / dt; return 2 * x - x * x - 1; }
    if (t > 1 - dt) { x = (t - 1) / dt; return x * x + 2 * x + 1; }
    return 0;
}
static void test_alias(void)
{
    static const double F[3] = {523.25, 1661.22, 3520.0};
    static double x[NFFT];
    unsigned f, i;
    for (f = 0; f < 3; f++) {
        mv_hsaw_t h;
        const double dt = (double)inc_of(F[f]) / 4294967296.0;
        double ours, p2, nv;
        fresh(&h, 5u); render(&h, F[f], 64, 0, 0, NFFT, 16);
        for (i = 0; i < NFFT; i++) x[i] = y[i];
        ours = alias_db(x, F[f]);
        for (i = 0; i < NFFT; i++) { const double u = fmod(0.37 + (i + 1) * dt, 1.0); x[i] = (2 * u - 1) - pblep(u, dt); }
        p2 = alias_db(x, F[f]);
        for (i = 0; i < NFFT; i++) { const double u = fmod(0.37 + (i + 1) * dt, 1.0); x[i] = 2 * u - 1; }
        nv = alias_db(x, F[f]);
        printf("alias at %7.2f Hz: ours %6.1f dB, 2-point polyBLEP %6.1f, naive %6.1f\n", F[f], ours, p2, nv);
        CHECK(ours < nv - 25, "%.0f Hz: %.1f dB vs naive %.1f", F[f], ours, nv);
        if (f > 0) CHECK(ours < p2 - 8, "%.0f Hz: %.1f dB vs 2-point %.1f", F[f], ours, p2);
    }
}

static void test_sub(void)
{
    mv_hsaw_t h;
    double p0 = 0, p64 = 0;
    uint32_t k;
    fresh(&h, 3u); render(&h, 110.25, 0, 0, 127, 44100, 16);
    {   /* SUB 127, one saw: a square at 55 Hz, +-full: |y| near full scale away from the edges */
        uint32_t i, near = 0;
        for (i = 100; i < 44100; i++) near += abs(abs(y[i]) - 32767) < 400;
        CHECK(near > 44000 * 95 / 100, "SUB 127: only %u of 44000 samples at the square's level", near);
    }
    for (k = 0; k < 16; k++) {
        fresh(&h, 11u + k * 104729u); render(&h, 110.25, 64, 127, 0, 44100, 16); p0 += rms(100, 44000) * rms(100, 44000);
        fresh(&h, 11u + k * 104729u); render(&h, 110.25, 64, 127, 64, 44100, 16); p64 += rms(100, 44000) * rms(100, 44000);
    }
    /* equal power of saw and sub GAINS; a square has 3x a saw's power at the same peak, so the expected sum is
     * saw^2 + 3 sub^2 of the saws-only power */
    {
        const double b = MV_HSAW_SUB_Q15[4] / 32768.0, want = (1 - b * b) + 3 * b * b;
        CHECK(fabs(10 * log10(p64 / p0 / want)) < 1.0, "SUB 64: %.2f dB off the equal-power gains", 10 * log10(p64 / p0 / want));
    }
}

int main(void)
{
    test_layout();
    test_steps();
    test_blocks();
    test_level();
    test_alias();
    test_sub();
    printf("mv_hsaw_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
