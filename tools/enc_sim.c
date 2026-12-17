/* SPDX-License-Identifier: GPL-3.0-only */
/* tools/enc_sim.c: a model of the FM-1 encoder decoder (firmware/hal/fm1_input.h fm1__frame, copied below with
 * FM1_ENC_CONFIRM as a variable) against a hand turning a detented knob, sampled once a frame (1.1 ms) with a
 * random phase. Prints the clicks counted out of 20, turned from rest, at each speed (Kris 17 Dec:
 * claude/jt80x0-encoder-decoder-proposal-2026-12-17.md). The hand is a guess (even speed or a snap a click,
 * 0.3 ms of contact bounce at each edge): the FM-1 decides.
 *   cc -O2 -o build/enc_sim tools/enc_sim.c -lm && build/enc_sim */
#include <stdio.h>
#include <stdint.h>
#include <math.h>

#define REST_FRAMES 900u
static unsigned CONFIRM = 2u;

typedef struct { uint8_t prev, last, rest; uint16_t still; int8_t sub; int16_t steps; } enc_t;

static void frame(enc_t *e, uint32_t cur)       /* fm1__frame for one encoder */
{
    uint32_t idx;
    if (cur != e->last) {
        e->last = (uint8_t)cur; e->still = 0;
        if (CONFIRM >= 2u || e->prev == 0xFF) return;
    }
    if (e->prev == 0xFF) { e->prev = (uint8_t)cur; e->rest = (uint8_t)cur; }
    if (e->still < 0xFFFFu && ++e->still == REST_FRAMES && cur != e->rest) { e->rest = (uint8_t)cur; e->sub = 0; }
    if (cur == e->prev) return;
    idx = (uint32_t)e->prev << 2 | cur;
    if ((0x4182u >> idx) & 1u) e->sub++;
    else if ((0x2814u >> idx) & 1u) e->sub--;
    else if (e->sub > 0) e->sub = (int8_t)(e->sub + 2);
    else if (e->sub < 0) e->sub = (int8_t)(e->sub - 2);
    e->prev = (uint8_t)cur;
    if (e->sub > 100 || e->sub < -100) e->sub = 0;
    if (cur == e->rest) {
        int32_t n = e->sub < 0 ? -e->sub : e->sub;
        n = n >= 2 ? (n + 2) / 4 : 0;
        e->steps = (int16_t)(e->steps + (e->sub < 0 ? -n : n));
        e->sub = 0;
    }
}

static uint32_t rs = 1;
static double rnd(void) { rs = rs * 1664525u + 1013904223u; return (double)(rs >> 8) / 16777216.0; }
static const uint32_t GRAY[4] = {0, 1, 3, 2};   /* + = 00 01 11 10 (the 0x4182 table) */

static int quad(double a, double ph)            /* the state at a (detents; rest 00 on the integers) */
{
    double f = a - floor(a), fa = fmod(f - 0.125 - ph + 2.0, 1.0), fb = fmod(f - 0.375 + 2.0, 1.0);
    return (fa < 0.5) << 1 | (fb < 0.5);
}

/* n clicks at per ms each, from rest; snap: the share of a click's time the knob moves */
static int turn(int n, double per, double ph, double bounce, double snap)
{
    enc_t e = {0xFF, 0xFF, 0, 0, 0, 0};
    double t, t0 = 50.0 + rnd() * 1.1, tend = t0 + n * per;
    for (t = 0; t < t0; t += 1.1) frame(&e, 0);
    for (; t < tend + 300.0; t += 1.1) {
        double a = n, x, k, f, g;
        int s;
        if (t < tend) {
            x = (t - t0) / per; k = floor(x); f = x - k;
            g = f < (1 - snap) / 2 ? 0 : f > (1 + snap) / 2 ? 1 : (f - (1 - snap) / 2) / snap;
            a = k + g;
        }
        s = quad(a, ph);
        if (bounce > 0 && t < tend) {           /* near an edge: either side, at random */
            int s1 = quad(a + bounce / per, ph), s0 = quad(a - bounce / per, ph);
            if (s1 != s && rnd() < 0.5) s = s1; else if (s0 != s && rnd() < 0.5) s = s0;
        }
        frame(&e, GRAY[s]);
    }
    return e.steps;
}

int main(void)
{
    static const double PER[] = {60, 40, 25, 15, 10, 7, 5};
    double snap;
    unsigned c, i, k;
    for (snap = 1.0; snap > 0.2; snap -= 0.7) {
        printf("\nsnap %.1f (1: even speed through a click; 0.3: the knob moves in 30%% of it)\n", snap);
        printf("ms a click:   "); for (i = 0; i < 7u; i++) printf("%6.0f", PER[i]); printf("   (clicks counted of 20)\n");
        for (c = 2u; c >= 1u; c--) {
            CONFIRM = c; rs = 1;
            printf("CONFIRM %u     ", c);
            for (i = 0; i < 7u; i++) {
                double s = 0;
                for (k = 0; k < 200u; k++) s += turn(20, PER[i], 0.03 * (rnd() - 0.5), 0.3, snap);
                printf("%6.1f", s / 200.0);
            }
            printf("\n");
        }
    }
    /* at rest, bounce only (a knob touched, never clicked): CONFIRM 1 must count nothing */
    for (c = 2u; c >= 1u; c--) {
        enc_t e = {0xFF, 0xFF, 0, 0, 0, 0};
        CONFIRM = c; rs = 7;
        uint32_t side = 1u;                     /* the side the knob leans to: changes every ~50 ms (it can't
                                                   reach the other neighbour without passing rest) */
        uint32_t st = 0u, lean = 0u;
        for (k = 0; k < 20000u; k++) {
            if (k % 45u == 0u) lean = 1u;       /* time to change side: done at the next read on rest */
            if (lean && st == 0u) { side = rnd() < 0.5 ? 1u : 3u; lean = 0u; }
            st = lean || rnd() >= 0.3 ? 0u : GRAY[side];
            frame(&e, st);
        }
        printf("CONFIRM %u, 22 s of wobble at rest (a neighbour 30%% of reads): %d steps\n", c, e.steps);
    }
    return 0;
}
