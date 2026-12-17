/* SPDX-License-Identifier: GPL-3.0-only */
/* mv_accel.h: knob acceleration by the time per detent, whatever the main loop's pass time (Kris 17 Dec) */
#include <stdio.h>
#include "mv_accel.h"

static int n, bad;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* cnt detents of dir, one every gap ms from t0, taken by a main loop that passes every pass ms (the steps a
 * pass makes, as mv_ui_input); *t ends at the last pass. Returns the steps made. */
static int32_t spin(mv_accel_t *a, uint32_t *t, int cnt, int dir, uint32_t gap, uint32_t pass)
{
    uint32_t t0 = *t, tp = t0, owed = 0, done = 0;
    int32_t steps = 0;
    while (done < (uint32_t)cnt) {
        uint32_t arrived;
        tp += pass;
        arrived = (tp - t0) / gap + 1u;         /* detents at t0, t0 + gap, ... up to tp */
        if (arrived > (uint32_t)cnt) arrived = (uint32_t)cnt;
        owed = arrived - done;
        if (owed) { steps += mv_accel(a, dir * (int32_t)owed, tp); done = arrived; }
    }
    *t = tp;
    return steps;
}

int main(void)
{
    mv_accel_t a;
    uint32_t t = 1000;
    int32_t s, s1, s5, s45;

    /* single clicks, any time apart: one step each */
    mv_accel_reset(&a);
    CHECK(mv_accel(&a, 1, 1000) == 1); CHECK(mv_accel(&a, 1, 1200) == 1); CHECK(mv_accel(&a, -1, 1205) == -1);
    CHECK(mv_accel(&a, 0, 1210) == 0);

    /* a whole turn in one pass, from rest (the host scripts' "enc K N"): exactly N */
    mv_accel_reset(&a);
    CHECK(mv_accel(&a, 20, 5000) == 20); CHECK(mv_accel(&a, -7, 9000) == -7);

    /* a slow turn (60 ms a detent): one step a detent, at every pass time */
    mv_accel_reset(&a); t = 1000; CHECK(spin(&a, &t, 20, 1, 60, 1) == 20);
    mv_accel_reset(&a); t = 1000; CHECK(spin(&a, &t, 20, 1, 60, 45) == 20);

    /* 30 ms a detent: settles at x2 */
    mv_accel_reset(&a); t = 1000; s = spin(&a, &t, 20, 1, 30, 1);
    CHECK(s >= 30 && s <= 40);
    /* 15 ms: x4 after the ramp */
    mv_accel_reset(&a); t = 1000; s = spin(&a, &t, 20, 1, 15, 1);
    CHECK(s >= 55 && s <= 80);
    /* 5 ms: x8 after the ramp; a sweep of 0..127 needs well under 20 detents */
    mv_accel_reset(&a); t = 1000; s = spin(&a, &t, 20, 1, 5, 1);
    CHECK(s >= 127);

    /* THE FIX: the same hand (15 ms a detent) with the loop passing every 1, 5 or 45 ms (a busy page) gives
     * about the same steps. The old rule (passes < 40 ms apart x4) gave 93 at 1 ms and 24 at 45 ms. */
    mv_accel_reset(&a); t = 1000; s1 = spin(&a, &t, 24, 1, 15, 1);
    mv_accel_reset(&a); t = 1000; s5 = spin(&a, &t, 24, 1, 15, 5);
    mv_accel_reset(&a); t = 1000; s45 = spin(&a, &t, 24, 1, 15, 45);
    printf("15 ms a detent, 24 detents: %d / %d / %d steps (passes 1 / 5 / 45 ms)\n", s1, s5, s45);
    CHECK(s1 >= 60 && s5 >= 60 && s45 >= 50);
    CHECK(s1 - s45 <= 30 && s45 - s1 <= 30);

    /* the direction changes mid-spin: that detent is x1, back the other way */
    mv_accel_reset(&a); t = 1000; (void)spin(&a, &t, 20, 1, 5, 1);
    CHECK(mv_accel(&a, -1, t + 5) == -1);
    /* a pause of MV_ACC_IDLE: the next detent is x1 */
    mv_accel_reset(&a); t = 1000; (void)spin(&a, &t, 20, 1, 5, 1);
    CHECK(mv_accel(&a, 1, t + MV_ACC_IDLE) == 1);
    /* fm1_ms wrapping through 0 mid-turn: still accelerates, no x8 from a huge dt */
    mv_accel_reset(&a); t = 0xFFFFFF00u; s = spin(&a, &t, 40, 1, 15, 3);
    CHECK(s >= 100 && s <= 160);

    printf("mv_accel_test: %d checks, %d failed\n", n, bad);
    return bad != 0;
}
