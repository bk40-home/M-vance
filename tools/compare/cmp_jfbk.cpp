// SPDX-License-Identifier: GPL-3.0-only
// cmp_jfbk.cpp — the exact FEEDBACK OSC loop (jx_step in firmware/src/mv_osc.c) against the JT-8000's
// JpFeedbackOsc::loopStep, loop sample by loop sample at 88.2 kHz (PC only). Both are integer, so they must agree
// EXACTLY and for as long as you run them: any difference is a port error. Cells cover the knobs, notes, and a
// move of both knobs and the pitch mid-run (the glides).
//
//   g++ -std=c++17 -O2 -I$JT -Ifirmware/src -Ifirmware/gen tools/compare/cmp_jfbk.cpp
//       $JT/core/dsp/JpFeedbackOsc.cpp -o cmp_jfbk && ./cmp_jfbk
#include <cmath>
#include <cstdio>
#include <vector>
#define private public                              // reach the JT's loop state (test tool only)
#include "core/dsp/JpFeedbackOsc.h"
#undef private
extern "C" {
#include "mv_fixed.h"
#include "mv_tables.h"
#include "mv_pitch.c"
#include "mv_osc.c"
}

static_assert(MV_JFBK_LEN <= JT::JpFeedbackOsc::kLineLen, "the JT line must hold the M-vance one");

int main()
{
    struct Cell { double hz; int h, fb, h2, fb2; double hz2; } cells[] = {
        {130.8128, 127, 64, 127, 64, 130.8128}, {130.8128, 64, 64, 100, 80, 130.8128}, {523.2511, 32, 127, 0, 0, 523.2511},
        {261.6256, 16, 80, 120, 48, 196.0}, {98.0, 110, 96, 20, 127, 110.0}, {1046.502, 64, 112, 64, 112, 1046.502}};
    const long N = 400000;                               // 4.5 s of loop samples per cell
    int bad = 0;
    for (const Cell& c : cells) {
        const uint32_t inc = (uint32_t)llround(c.hz / 44100.0 * 4294967296.0);
        const uint32_t inc2 = (uint32_t)llround(c.hz2 / 44100.0 * 4294967296.0);
        if (inc < JX_MIN_INC) { printf("%.1f Hz is below the exact loop (44.1 kHz loop plays it): skipped\n", c.hz); continue; }
        std::vector<int16_t> jl(JT::JpFeedbackOsc::kLineLen, 0);
        static int16_t ml[MV_JFBK_LEN];
        JT::JpFeedbackOsc jt; jt.attachStorage(jl.data());
        mv_jfbk_t mv; mv_jfbk_init(&mv, ml); mv_jfbk_key(&mv, 0);
        long diff = -1;
        for (long i = 0; i < N; ++i) {
            const bool late = i >= N / 2;
            const uint32_t in = late ? inc2 : inc;
            const int H = late ? c.h2 : c.h, F = late ? c.fb2 : c.fb;
            if (i % 128 == 0) {                          // both take their targets from the M-vance set, as integers
                mv_jfbk_set(&mv, in, (uint32_t)H, (uint32_t)F);
                jt._perTgt = mv.xperT; jt._hTgt = mv.xhT; jt._gTgt = mv.xgT;
            }
            const int32_t a = jx_step(&mv);
            jt.loopStep(mv.xinc);
            const int32_t b = (int32_t)jt._hist[(jt._produced - 1u) & 63u];
            if (a != b) { diff = i; break; }
        }
        printf("%7.1f Hz H %3d FB %3d -> %3d/%3d %6.1f Hz: %s", c.hz, c.h, c.fb, c.h2, c.fb2, c.hz2,
               diff < 0 ? "identical" : "DIFFERS");
        if (diff >= 0) { printf(" at loop sample %ld", diff); ++bad; }
        printf("\n");
    }
    printf("cmp_jfbk: %s\n", bad ? "FAIL" : "all identical");
    return bad != 0;
}
