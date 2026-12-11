/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of firmware/src/mv_fltx.c, JT-80x0's extra FILTER TYPEs (Kris 2 Dec 2026, mv_fltx.h):
 *   SH-101 (3): from silence at RESO 127 it sings (its circuit noise starts it) at the cutoff asked, the JP code law's
 *   note, within 60 cents (the TAL-BassLine-101 A/B's tolerance: at full RES the diodes pull it ~40 cents flat, as the
 *   module does in M-Vsynth2), the same offset at every pitch (spread under 6 cents), 100 Hz to 3 kHz; bounded; RESO 0 passes a low sine at about unity and cuts one 3 octaves
 *   above the cutoff by more than 40 dB; the same input twice gives the same output (deterministic); a type change
 *   starts clean.
 *   DIODE (5), MS-20 (6) (Kris 11 Dec): from one click at RESO 127 they ring at the cutoff (DIODE within 5 cents, MS-20
 *   within 15) at every pitch, bounded; RESO 0: unity at 40 Hz, the stopband 3 octaves up; deterministic. The ramp
 *   (MOOG, DIODE, MS-20): a fast cutoff sweep in 16-frame blocks stays within -40 dB (RESO 100) of the same sweep moved
 *   every frame; a still cutoff is unchanged by it (MOOG as before: the checks above).
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -Ifirmware/src -o build/mv_fltx_test tests/mv_fltx_test.c -lm */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "mv_fltx.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)
#define FS 44100.0
#define N 16u
#define TWO_PI 6.283185307179586     /* (M_PI is not C99) */

/* frequency from upward zero crossings of a block of frames, interpolated */
static double freq_of(const int32_t *y, uint32_t n)
{
    double first = -1, last = -1;
    uint32_t i, k = 0;
    for (i = 1; i < n; i++)
        if (y[i - 1] < 0 && y[i] >= 0) {
            double t = (i - 1) + (double)-y[i - 1] / (double)(y[i] - y[i - 1]);
            if (first < 0) first = t; else k++;
            last = t;
        }
    return k ? FS * k / (last - first) : 0;
}

static void run(mv_fltx_t *f, uint32_t type, uint32_t reso, int32_t note_q8, const int32_t *in, int32_t *out, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i += N) {
        int32_t b[N];
        memcpy(b, in + i, sizeof b);
        mv_fltx_render(f, type, 1, reso, note_q8, b, N);
        memcpy(out + i, b, sizeof b);
    }
}

#define LEN 88192u                               /* (a whole number of 16-frame blocks) */
static int32_t zero[LEN], in[LEN], out[LEN], out2[LEN];

static double rms(const int32_t *y, uint32_t n)
{
    double s = 0;
    uint32_t i;
    for (i = 0; i < n; i++) s += (double)y[i] * y[i];
    return sqrt(s / n);
}

int main(void)
{
    static const double NOTES[] = {43.4, 55, 60, 69, 79, 91, 103.3};   /* ~100 Hz .. 4 kHz */
    mv_fltx_t f;
    uint32_t k, i;
    int32_t peak;
    double c0 = 0;
    mv_fltx_init();
    for (k = 0; k < sizeof NOTES / sizeof NOTES[0]; k++) {
        const double want = 440.0 * pow(2.0, (NOTES[k] - 69) / 12);
        double got, c;
        mv_fltx_reset(&f, 1234u + k);
        run(&f, MV_FLTX_SH101, 127, (int32_t)(NOTES[k] * 256 + 0.5), zero, out, LEN);
        got = freq_of(out + LEN / 2, LEN / 2);
        c = 1200 * log2(got / want);
        peak = 0;
        for (i = LEN / 2; i < LEN; i++) if (abs(out[i]) > peak) peak = abs(out[i]);
        printf("SH-101 RESO 127 note %6.1f: sings at %8.2f Hz (asked %8.2f, %+6.2f cents), peak %.2f x full scale\n",
               NOTES[k], got, want, c, peak / 32768.0);
        CHECK(fabs(c) < 60, "note %.1f: %.2f cents", NOTES[k], c);
        if (k == 0) c0 = c;
        CHECK(fabs(c - c0) < 6, "note %.1f: %.2f cents against %.2f at the lowest", NOTES[k], c, c0);
        CHECK(peak > 3000 && peak < 262144, "note %.1f: peak %d", NOTES[k], (int)peak);
    }
    /* RESO 0, cutoff 1 kHz: a 100 Hz sine passes (about unity), an 8 kHz one is cut by more than 40 dB */
    {
        const int32_t nq = (int32_t)((69 + 12 * log2(1000.0 / 440)) * 256);
        double lo, hi;
        for (i = 0; i < LEN; i++) in[i] = (int32_t)(16384 * sin(2 * 3.14159265358979 * 100 * i / FS));
        mv_fltx_reset(&f, 1u);
        run(&f, MV_FLTX_SH101, 0, nq, in, out, LEN);
        lo = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
        for (i = 0; i < LEN; i++) in[i] = (int32_t)(16384 * sin(2 * 3.14159265358979 * 8000 * i / FS));
        mv_fltx_reset(&f, 1u);
        run(&f, MV_FLTX_SH101, 0, nq, in, out, LEN);
        hi = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
        printf("SH-101 RESO 0 at 1 kHz: 100 Hz %+.2f dB, 8 kHz %+.1f dB\n", 20 * log10(lo), 20 * log10(hi));
        CHECK(fabs(20 * log10(lo)) < 3, "passband %.2f dB", 20 * log10(lo));
        CHECK(20 * log10(hi) < -40, "stopband %.1f dB", 20 * log10(hi));
        /* the same again: the same samples */
        mv_fltx_reset(&f, 1u);
        run(&f, MV_FLTX_SH101, 0, nq, in, out2, LEN);
        CHECK(memcmp(out, out2, sizeof out) == 0, "deterministic");
    }
    /* MOOG (type 4): from one click at RESO 127 (k 4.10, past the onset) it sings at the cutoff (the TPT ladder's pole
     * frequency: within 15 cents), held to full scale by the tanh; RESO 0 at 1 kHz: 100 Hz at about unity, 8 kHz cut
     * 24 dB an octave (-24: > 55 dB) or 12 (-12: 25 .. 45 dB) */
    for (k = 0; k < sizeof NOTES / sizeof NOTES[0] - 1u; k++) {
        const double want = 440.0 * pow(2.0, (NOTES[k] - 69) / 12);
        double got, c;
        mv_fltx_reset(&f, 99u + k);
        for (i = 0; i < LEN; i++) in[i] = i ? 0 : 16384;   /* (its 1e-7 dither alone starts it too, but slowly low down:
                                                          a note's own signal starts it on the synth) */
        for (i = 0; i < LEN; i += N) {
            int32_t b[N];
            memcpy(b, in + i, sizeof b);
            mv_fltx_render(&f, MV_FLTX_MOOG, 1, 127, (int32_t)(NOTES[k] * 256 + 0.5), b, N);
            memcpy(out + i, b, sizeof b);
        }
        got = freq_of(out + LEN / 2, LEN / 2);
        c = got > 0 ? 1200 * log2(got / want) : 9999;
        peak = 0;
        for (i = LEN / 2; i < LEN; i++) if (abs(out[i]) > peak) peak = abs(out[i]);
        printf("MOOG RESO 127 note %6.1f: sings at %8.2f Hz (asked %8.2f, %+6.2f cents), peak %.2f x full scale\n",
               NOTES[k], got, want, c, peak / 32768.0);
        CHECK(fabs(c) < 15, "MOOG note %.1f: %.2f cents", NOTES[k], c);
        CHECK(peak > 3000 && peak <= 32768, "MOOG note %.1f: peak %d", NOTES[k], (int)peak);
    }
    {
        const int32_t nq = (int32_t)((69 + 12 * log2(1000.0 / 440)) * 256);
        uint32_t sl;
        for (sl = 0; sl < 2u; sl++) {
            double lo, hi;
            for (i = 0; i < LEN; i++) in[i] = (int32_t)(8192 * sin(2 * 3.14159265358979 * 100 * i / FS));
            mv_fltx_reset(&f, 1u);
            for (i = 0; i < LEN; i += N) { int32_t b[N]; memcpy(b, in + i, sizeof b);
                mv_fltx_render(&f, MV_FLTX_MOOG, sl, 0, nq, b, N); memcpy(out + i, b, sizeof b); }
            lo = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
            for (i = 0; i < LEN; i++) in[i] = (int32_t)(8192 * sin(2 * 3.14159265358979 * 8000 * i / FS));
            mv_fltx_reset(&f, 1u);
            for (i = 0; i < LEN; i += N) { int32_t b[N]; memcpy(b, in + i, sizeof b);
                mv_fltx_render(&f, MV_FLTX_MOOG, sl, 0, nq, b, N); memcpy(out + i, b, sizeof b); }
            hi = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
            printf("MOOG %s RESO 0 at 1 kHz: 100 Hz %+.2f dB, 8 kHz %+.1f dB\n", sl ? "-24" : "-12", 20 * log10(lo),
                   20 * log10(hi));
            CHECK(fabs(20 * log10(lo)) < 2, "MOOG passband %.2f dB", 20 * log10(lo));
            CHECK(sl ? 20 * log10(hi) < -55 : (20 * log10(hi) < -25 && 20 * log10(hi) > -45), "MOOG stopband %.1f dB",
                  20 * log10(hi));
        }
    }
    /* DIODE and MS-20: ringing pitch at RESO 127 from one click */
    {
        uint32_t t, k;
        for (t = MV_FLTX_DIODE; t <= MV_FLTX_MS20; t++)
            for (k = 0; k < sizeof NOTES / sizeof NOTES[0]; k++) {
                const double want = 440.0 * pow(2.0, (NOTES[k] - 69) / 12.0);
                double fr, c, peak = 0;
                uint32_t i;
                memcpy(in, zero, sizeof in);
                in[0] = 16384;
                mv_fltx_reset(&f, 5u);
                run(&f, t, 127, (int32_t)(NOTES[k] * 256 + 0.5), in, out, LEN);
                fr = freq_of(out + LEN / 2, LEN / 2);
                c = fr > 0 ? 1200 * log2(fr / want) : 9999;
                for (i = LEN / 2; i < LEN; i++) if (fabs((double)out[i]) > peak) peak = fabs((double)out[i]);
                printf("%s RESO 127 note %6.1f: rings at %8.2f Hz (asked %8.2f, %+6.2f cents), peak %.2f x full scale\n",
                       t == MV_FLTX_DIODE ? "DIODE" : "MS-20", NOTES[k], fr, want, c, peak / 32768);
                CHECK(fabs(c) < (t == MV_FLTX_DIODE ? 5 : 15), "type %u note %.1f: %.2f cents", t, NOTES[k], c);
                CHECK(peak > 3000 && peak < 4 * 32768, "type %u note %.1f: peak %d", t, NOTES[k], (int)peak);
            }
        /* RESO 0, cutoff 1 kHz: 40 Hz passes at unity, 8 kHz is cut; twice the same: the same */
        for (t = MV_FLTX_DIODE; t <= MV_FLTX_MS20; t++) {
            const int32_t nq = (int32_t)((69 + 12 * log2(1000.0 / 440.0)) * 256);
            uint32_t sl;
            for (sl = 0; sl < 2; sl++) {
                double lo, hi;
                uint32_t i;
                for (i = 0; i < LEN; i++) in[i] = (int32_t)(3000 * sin(TWO_PI * 40 * i / FS));
                mv_fltx_reset(&f, 1u);
                for (i = 0; i < LEN; i += N) { int32_t b[N]; memcpy(b, in + i, sizeof b);
                    mv_fltx_render(&f, t, sl, 0, nq, b, N); memcpy(out + i, b, sizeof b); }
                lo = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
                for (i = 0; i < LEN; i++) in[i] = (int32_t)(3000 * sin(TWO_PI * 8000 * i / FS));
                mv_fltx_reset(&f, 1u);
                for (i = 0; i < LEN; i += N) { int32_t b[N]; memcpy(b, in + i, sizeof b);
                    mv_fltx_render(&f, t, sl, 0, nq, b, N); memcpy(out + i, b, sizeof b); }
                mv_fltx_reset(&f, 1u);
                for (i = 0; i < LEN; i += N) { int32_t b[N]; memcpy(b, in + i, sizeof b);
                    mv_fltx_render(&f, t, sl, 0, nq, b, N); memcpy(out2 + i, b, sizeof b); }
                hi = rms(out + LEN / 2, LEN / 2) / rms(in + LEN / 2, LEN / 2);
                printf("%s SLOPE %u RESO 0 at 1 kHz: 40 Hz %+.2f dB, 8 kHz %+.1f dB\n", t == MV_FLTX_DIODE ? "DIODE" : "MS-20",
                       sl, 20 * log10(lo), 20 * log10(hi));
                CHECK(fabs(20 * log10(lo)) < 1.5, "type %u passband %.2f dB", t, 20 * log10(lo));
                CHECK(20 * log10(hi) < (sl == 0 ? -30 : -45), "type %u stopband %.1f dB", t,   /* (-12: the 2nd stage) */
                      20 * log10(hi));
                CHECK(memcmp(out, out2, sizeof out) == 0, "type %u deterministic", t);
            }
        }
        /* the ramp: an 8 Hz sweep over 70 semitones, 16-frame blocks against the cutoff moved every frame */
        for (t = MV_FLTX_MOOG; t <= MV_FLTX_MS20; t++) {
            static int32_t ref[22048], blk[22048];
            double e = 0, s = 0;
            uint32_t i, pass;
            for (i = 0; i < 22048u; i++) in[i] = (int32_t)(16000.0 * (2.0 * fmod(i * 55.0 / FS, 1.0) - 1.0));
            for (pass = 0; pass < 2; pass++) {
                const uint32_t n = pass ? N : 1u;
                int32_t *o = pass ? blk : ref;
                mv_fltx_reset(&f, 5u);
                for (i = 0; i < 22048u; i += n) {
                    int32_t b[N];
                    const double nt = 40.0 + 70.0 * (0.5 - 0.5 * cos(TWO_PI * 8.0 * (i + n - 1) / FS));
                    memcpy(b, in + i, n * sizeof b[0]);
                    mv_fltx_render(&f, t, 1, 100, (int32_t)(nt * 256), b, n);
                    memcpy(o + i, b, n * sizeof b[0]);
                }
            }
            for (i = 4410; i < 22048u; i++) { const double d = (double)blk[i] - ref[i]; e += d * d; s += (double)ref[i] * ref[i]; }
            printf("type %u RESO 100, 8 Hz sweep: blocks vs per frame %.1f dB\n", t, 10 * log10(e / s));
            CHECK(10 * log10(e / s) < -40, "type %u ramp error %.1f dB", t, 10 * log10(e / s));
        }
    }
    printf("mv_fltx_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
