/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of AJ SAW (OSC1 9, JT-80x0's own; Kris 10 Dec 2026): mv_osc_render MV_W_AJSAW, the Alpha Juno PWM saw.
 *   1. CTRL1 0 is a plain saw: sample for sample the band-limited (2ph - 1) - blep the other waves use.
 *   2. No DC at any PW (the analytic mean mv_osc_shape subtracts): |mean| < 16 LSB over 1 s.
 *   3. Fixed point against a double reference of the same model (gate at 2x pitch, 4 polyBLEPs a cycle): <= 6 LSB
 *      (measured 2..4.5: the blep's 32-bit division).
 *   4. Band limiting: worst alias below 8 kHz at 523 / 1661 / 3521 Hz within 3 dB of the reference's, and at least
 *      20 dB under the naive (unsmoothed) gated saw's.
 *   5. Sync and X-MOD renders stay in range (|y| <= 2 x full scale: the thinnest PW's teeth reach ~1.9).
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -Ifirmware/src -Ifirmware/gen \
 *      -o build/mv_ajsaw_test tests/mv_ajsaw_test.c -lm */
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
#define LEN 44100u
#define NFFT 65536u
#define PI 3.14159265358979323846
static int32_t y[NFFT];
static double re[NFFT], im[NFFT], xr[NFFT];

static uint32_t inc_of(double f) { return (uint32_t)(f / FS * 4294967296.0 + 0.5); }

static void render(uint32_t c1, double f, uint32_t n)
{
    mv_osc_t o;
    uint32_t i;
    memset(&o, 0, sizeof o);
    o.inc = inc_of(f);
    mv_osc_shape(&o, MV_W_AJSAW, c1, 0);
    for (i = 0; i < n; i += 16u) mv_osc_render(&o, MV_W_AJSAW, y + i, n - i < 16u ? n - i : 16u);
}

/* the reference: the same model in double. polyBLEP residual of a unit step at distance t (cycles) after it */
static double pblep(double t, double dt)
{
    double x;
    t -= floor(t);
    if (t < dt) { x = t / dt; return 2 * x - x * x - 1; }
    if (t > 1 - dt) { x = (t - 1) / dt; return x * x + 2 * x + 1; }
    return 0;
}
static void reference(uint32_t c1, double f, uint32_t n, int smooth)
{
    const double d = c1 / 127.0 * 127.0 / 128.0, dt = (double)inc_of(f) / 4294967296.0, m = (2 - d - d * d) / 4;
    uint32_t i;
    for (i = 0; i < n; i++) {
        const double u = fmod(i * dt + dt, 1.0);   /* (mv_osc steps the phase, then reads it) */
        double v = fmod(2 * u, 1.0) >= d ? u : 0;
        if (smooth)                             /* unipolar jumps -1 at 0, -1/2 at 1/2, +d/2, +(1/2 + d/2): half a residual each */
            v += 0.5 * (-pblep(u, dt) - 0.5 * pblep(u - 0.5, dt) + d / 2 * pblep(u - d / 2, dt)
                        + (0.5 + d / 2) * pblep(u - 0.5 - d / 2, dt));
        xr[i] = 2 * (v - m) * 32768;
    }
}

/* radix-2 FFT in place */
static void fft(void)
{
    uint32_t i, j, len, k;
    for (i = 1, j = 0; i < NFFT; i++) {
        uint32_t b = NFFT >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j |= b;
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (len = 2; len <= NFFT; len <<= 1) {
        const double a = -2 * PI / len, wr = cos(a), wi = sin(a);
        for (i = 0; i < NFFT; i += len) {
            double cr = 1, ci = 0;
            for (k = 0; k < len / 2; k++) {
                const double ur = re[i + k], ui = im[i + k];
                const double vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
                const double vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr, t = cr * wr - ci * wi;
                re[i + k] = ur + vr; im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
                ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
}
/* the worst non-harmonic bin below 8 kHz against the strongest bin, dB (Blackman window) */
static double alias_db(const double *x, double f)
{
    double top = 0, worst = 0;
    uint32_t i;
    for (i = 0; i < NFFT; i++) {
        const double w = 0.42 - 0.5 * cos(2 * PI * i / NFFT) + 0.08 * cos(4 * PI * i / NFFT);
        re[i] = x[i] * w; im[i] = 0;
    }
    fft();
    for (i = 1; i < NFFT / 2; i++) {
        const double fr = i * FS / NFFT, mag = sqrt(re[i] * re[i] + im[i] * im[i]), h = fr / f;
        if (mag > top) top = mag;
        if (fr < 20 || fr > 8000 || fabs(h - floor(h + 0.5)) * f < 6) continue;
        if (mag > worst) worst = mag;
    }
    return 20 * log10(worst / top);
}

int main(void)
{
    static const uint32_t PWS[5] = {0, 32, 64, 96, 127};
    static const double F[3] = {523.25, 1661.2, 3520.7};
    uint32_t k, i, p;

    /* 1. PW 0 = the band-limited saw, exactly */
    for (k = 0; k < 3u; k++) {
        const uint32_t inc = inc_of(F[k]), incq = (inc >> 15) | 1u;
        uint32_t ph = 0, bad = 0;
        render(0, F[k], LEN);
        for (i = 0; i < LEN; i++) {
            ph += inc;
            if (y[i] != (int32_t)(ph >> 16) - 32768 - blep(ph, inc, incq)) bad++;
        }
        CHECK(bad == 0, "PW 0 at %.0f Hz: %u samples differ from the plain saw", F[k], (unsigned)bad);
    }

    /* 2. DC, and 3. against the reference */
    for (p = 0; p < 5u; p++) {
        double s = 0, err = 0;
        render(PWS[p], 441.0, LEN);
        reference(PWS[p], 441.0, LEN, 1);
        for (i = 0; i < LEN; i++) {
            s += y[i];
            if (fabs(y[i] - xr[i]) > err) err = fabs(y[i] - xr[i]);
        }
        CHECK(fabs(s / LEN) < 16, "PW %u: DC %.1f LSB", (unsigned)PWS[p], s / LEN);
        CHECK(err <= 6, "PW %u: %.1f LSB from the reference", (unsigned)PWS[p], err);
        printf("ajsaw: PW %3u  DC %6.2f LSB  max error vs reference %.1f LSB\n", (unsigned)PWS[p], s / LEN, err);
    }

    /* 4. aliasing */
    for (k = 0; k < 3u; k++)
        for (p = 1; p < 5u; p += 2) {
            double a_fix, a_ref, a_naive;
            render(PWS[p], F[k], NFFT);
            for (i = 0; i < NFFT; i++) xr[i] = y[i];
            a_fix = alias_db(xr, F[k]);
            reference(PWS[p], F[k], NFFT, 1);
            a_ref = alias_db(xr, F[k]);
            reference(PWS[p], F[k], NFFT, 0);
            a_naive = alias_db(xr, F[k]);
            CHECK(a_fix <= a_ref + 3 && a_fix <= a_naive - 20, "%.0f Hz PW %u: alias %.1f dB (ref %.1f, naive %.1f)",
                  F[k], (unsigned)PWS[p], a_fix, a_ref, a_naive);
            printf("ajsaw: %7.1f Hz PW %3u  alias < 8 kHz %6.1f dB (reference %6.1f, naive %6.1f)\n", F[k],
                   (unsigned)PWS[p], a_fix, a_ref, a_naive);
        }

    /* 5. sync (a reset every 37 frames) and X-MOD (a swinging step, through zero) stay in range */
    {
        mv_osc_t o;
        static uint32_t rs[LEN];
        static int32_t dinc[LEN];
        int32_t mx = 0;
        memset(&o, 0, sizeof o);
        o.inc = inc_of(2000.0);
        for (i = 0; i < LEN; i++) {
            rs[i] = i % 37u ? MV_NO_RESET : 0u;
            dinc[i] = (int32_t)(sin(2 * PI * 300 * i / FS) * 2.0 * o.inc);
        }
        for (p = 0; p < 5u; p++) {
            mv_osc_shape(&o, MV_W_AJSAW, PWS[p], 0);
            for (i = 0; i < LEN; i += 16u) mv_osc_render_sync(&o, MV_W_AJSAW, y + i, 16u > LEN - i ? LEN - i : 16u, rs + i);
            for (i = 0; i < LEN; i++) if (abs(y[i]) > mx) mx = abs(y[i]);
            for (i = 0; i < LEN; i += 16u) mv_osc_render_fm(&o, MV_W_AJSAW, y + i, 16u > LEN - i ? LEN - i : 16u, dinc + i);
            for (i = 0; i < LEN; i++) if (abs(y[i]) > mx) mx = abs(y[i]);
        }
        CHECK(mx <= 65536, "sync / X-MOD peak %d", (int)mx);
        printf("ajsaw: sync / X-MOD peak %d (Q15)\n", (int)mx);
    }
    /* the modulation input (LFO1 via CTRL2) reaches the width: CTRL1 0 + a full-scale push = the thinnest PW */
    {
        mv_osc_t a, b;
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        mv_osc_shape(&a, MV_W_AJSAW, 0, 32768);   /* (+1.0 in Q15) */
        mv_osc_shape(&b, MV_W_AJSAW, 127, 0);
        CHECK(a.pw == b.pw && a.dc == b.dc, "LFO1 -> PW: %u vs %u", (unsigned)a.pw, (unsigned)b.pw);
    }
    printf("mv_ajsaw_test: %d of %d checks failed\n", fails, checks);
    return fails != 0;
}
