// SPDX-License-Identifier: GPL-3.0-only
// cmp_jfbk.cpp — the fixed-point feedback oscillator (mv_jfbk in firmware/src/mv_osc.c) against two references,
// sample by sample (PC only):
//   spec   the loop's equations in double, with the JP's 7-bit / 127-of-128 interpolation (graded)
//   JT     the JT-8000's float JpFeedbackOsc, which interpolates with full weights (shown, not graded)
// Same start phase and step, at the JT's 48 kHz (the servo and glide take their 48 kHz values here; the firmware's are
// 44.1 kHz's). The saw is the exact phase in all three. Short windows: the loop is chaotic in places, so any two
// arithmetics part company after a while. That is expected.
//
//   g++ -std=c++17 -O2 -I$JT -Ifirmware/src -Ifirmware/gen tools/compare/cmp_jfbk.cpp
//       $JT/core/dsp/JpFeedbackOsc.cpp -o cmp_jfbk && ./cmp_jfbk [pass dB, default -50]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "core/dsp/JpFeedbackOsc.h"
#include "core/AudioConfig.h"
extern "C" {
#include "mv_fixed.h"
#include "mv_tables.h"
#undef MV_JFBK_SERVO_Q16
#undef MV_JFBK_GLIDE_Q31
#define MV_JFBK_SERVO_Q16 60211
#define MV_JFBK_GLIDE_Q31 1945184
#include "mv_pitch.c"
#include "mv_osc.c"
}

static double sat(double v) { return v > 1 ? 1 : v < -1 ? -1 : v; }

static void spec(std::vector<double>& out, uint32_t inc, int H, int FB)
{
    const int L = MV_JFBK_LEN;
    std::vector<double> line(L, 0.0);
    int wr = 0;
    const double P = 4294967296.0 / inc, c = 1 - FB / 127.0, h = H / 254.0, g = 51.0 / 64 * (1 - c * c);
    const double kI = 88200.0 / 48000.0 / 256.0;
    uint32_t ph = 0x40000000u;
    double I = 0;
    auto tap = [&](double d) {
        const int k = (int)d, f7 = (int)((d - k) * 128);
        return (line[(wr - k + L) % L] * (127 - f7) + line[(wr - k - 1 + L) % L] * f7) / 128.0;
    };
    for (auto& y : out) {
        const double x = ph / 2147483648.0 - 1;
        const double s = sat(70.0 / 128 * x + 40.0 / 128 * sat(2 * tap(P)) + g * sat(2 * tap(P * (0.5 + h))));
        const double u = sat((1 - 1.0 / 512) * s + I);
        I -= kI * u;
        line[wr] = 42.0 / 64 * u;
        y = line[wr] * (1 / 1.4) / 0.5462;
        wr = (wr + 1) % L;
        ph += inc;
    }
}

int main(int argc, char **argv)
{
    const double pass = argc > 1 ? atof(argv[1]) : -50.0;
    const int N = getenv("CMP_N") ? atoi(getenv("CMP_N")) : 2048;
    const int notes[] = {36, 48, 60, 72, 84}, fbs[] = {0, 20, 32, 48, 64, 96, 127}, hs[] = {0, 40, 64, 100, 127};
    static int16_t line[MV_JFBK_LEN];
    static float jline[JT::JpFeedbackOsc::kDelaySamples];
    std::vector<int32_t> fx(N);
    std::vector<float> jt(N);
    std::vector<double> sp(N), es, ej;
    int over = 0;
    for (int h : hs)
        for (int n : notes)
            for (int fb : fbs) {
                const uint32_t inc = mv_pitch_inc(n * 256);
                JT::JpFeedbackOsc r;
                r.attachStorage(jline);
                r.setFrequency((float)((double)inc * JT::kSampleRate / 4294967296.0));
                r.setHarmonics(h / 127.0f);
                r.setFeedback(fb / 127.0f);
                r.noteOn(0.25f);
                r.render(jt.data(), N, nullptr, 0.0f);
                mv_jfbk_t f;
                mv_jfbk_init(&f, line);
                mv_jfbk_key(&f, 0x40000000u);
                mv_jfbk_set(&f, inc, (uint32_t)h, (uint32_t)fb);
                mv_jfbk_render(&f, fx.data(), (uint32_t)N);
                spec(sp, inc, h, fb);
                double e2 = 0, s2 = 0, j2 = 0, js = 0;
                for (int i = 0; i < N; i++) {
                    const double y = fx[i] / 32768.0;
                    e2 += (y - sp[i]) * (y - sp[i]); s2 += sp[i] * sp[i];
                    j2 += (y - jt[i]) * (y - jt[i]); js += (double)jt[i] * jt[i];
                }
                es.push_back(10 * std::log10((e2 + 1e-30) / (s2 + 1e-30)));
                ej.push_back(10 * std::log10((j2 + 1e-30) / (js + 1e-30)));
                if (es.back() > pass) { over++; printf("  over: n %d H %d FB %d: %.1f dB\n", n, h, fb, es.back()); }
            }
    std::sort(es.begin(), es.end());
    std::sort(ej.begin(), ej.end());
    printf("vs JT float: median %.1f dB, worst %.1f dB\n", ej[ej.size() / 2], ej.back());
    printf("cmp_jfbk: %zu cases of %d frames, vs spec median %.1f dB, worst %.1f dB, %d above the pass mark %.0f dB\n",
           es.size(), N, es[es.size() / 2], es.back(), over, pass);
    return over != 0;
}
