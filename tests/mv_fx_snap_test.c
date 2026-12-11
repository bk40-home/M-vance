/* SPDX-License-Identifier: GPL-3.0-only */
/* MV_DLY_SNAP (firmware/src/mv_fx.c, Kris 10 Dec: patch-lab/patch-lab-audition-variety-plan-2026-12-10.md, P1): a
 * DELAY TIME change takes the new tap at once when nothing sounds (a patch load in silence; the delay switched on),
 * and glides there as before while anything sounds (a program change mid-note, echoes still ringing), so held
 * notes and tails carry on unbroken. Built with -DMV_DLY_SNAP=0 every change glides (the checks marked "snap" fail).
 *   cc -std=c99 -O2 -Wall -Ifirmware/src -Ifirmware/gen -Ifirmware/hal tests/mv_fx_snap_test.c -o t && ./t */
#include <stdio.h>
#include <string.h>
#include "mv_fixed.c"
#include "mv_fx.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)
static mv_fx_t fx;
static uint8_t b[248];
static int32_t bus[64], out[128];

/* blocks of 64 frames through the FX: loud = a square wave on the bus (a note sounding), else silence */
static void run(int loud, int blocks)
{
    int k, i;
    for (k = 0; k < blocks; k++) {
        for (i = 0; i < 64; i++) bus[i] = loud ? ((i & 8) ? 8000 : -8000) : 0;
        memset(out, 0, sizeof out);
        mv_fx_out(&fx, bus, out, 64u);
    }
}

int main(void)
{
    mv_fx_init(&fx);
    b[63] = 4; b[64] = 40; b[66] = 127;         /* MONO LONG, TIME 40, LEVEL 127 */
    mv_fx_set(&fx, b, 0u, 0u);
    run(0, 2000);                               /* silence for longer than a line: the lines rest */
    b[64] = 90; mv_fx_set(&fx, b, 0u, 0u);      /* a patch load with nothing sounding */
    CHECK(fx.d_cl == fx.d_tl && fx.d_cr == fx.d_tr, "snap: a change in silence takes the new time at once "
          "(tap %ld, target %ld)", (long)fx.d_cl, (long)fx.d_tl);
    run(1, 200);                                /* a note sounding (held, or the sustain pedal down) */
    b[64] = 30; mv_fx_set(&fx, b, 0u, 0u);      /* a program change mid-note */
    CHECK(fx.d_cl != fx.d_tl, "glide: a change while a note sounds glides (tap %ld, target %ld)",
          (long)fx.d_cl, (long)fx.d_tl);
    run(0, 30);                                 /* the note released, its echoes still ringing */
    b[64] = 60; mv_fx_set(&fx, b, 0u, 0u);
    CHECK(fx.d_cl != fx.d_tl, "glide: a change while echoes ring glides (tap %ld, target %ld)",
          (long)fx.d_cl, (long)fx.d_tl);
    b[66] = 0; mv_fx_set(&fx, b, 0u, 0u);       /* the delay off, then on again at a new time */
    b[64] = 100; b[66] = 127; mv_fx_set(&fx, b, 0u, 0u);
    CHECK(fx.d_cl == fx.d_tl, "snap: switched on, the delay starts at its time (its lines are muted anyway)");
    printf("mv_fx_snap_test: %d of %d checks passed\n", checks - fails, checks);
    return fails != 0;
}
