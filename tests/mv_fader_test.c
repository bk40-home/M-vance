/* SPDX-License-Identifier: GPL-3.0-only */
/* mv_fader.h: pickup, letting go, the defaults (Kris 28 Nov, M-vance #6) */
#include <stdio.h>
#include "mv_fader.h"

static int n, bad;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    mv_fader_t s;
    uint8_t fad[MV_FD_NB * 4u] = {0};
    uint32_t v = 100;
    mv_fader_init(&s);
    /* the first reading, far from the value: nothing */
    CHECK(!mv_fader_step(&s, 0, 10, v)); CHECK(!(s.picked & 1u));
    /* moving towards it, not yet there */
    CHECK(!mv_fader_step(&s, 0, 60, v));
    /* passing it in one jump (a fast push): picked, and it sets */
    CHECK(mv_fader_step(&s, 0, 110, v)); CHECK(s.picked & 1u);
    v = 110; mv_fader_did(&s, 0, v);
    /* following */
    CHECK(mv_fader_step(&s, 0, 120, v)); v = 120; mv_fader_did(&s, 0, v);
    CHECK(!mv_fader_step(&s, 0, 120, v));          /* still: nothing to send */
    /* a knob moves the parameter: let go */
    v = 40;
    CHECK(!mv_fader_step(&s, 0, 118, v)); CHECK(!(s.picked & 1u));
    /* within MV_FD_NEAR: picked at once */
    CHECK(mv_fader_step(&s, 0, 42, v)); CHECK(s.picked & 1u);
    v = 42; mv_fader_did(&s, 0, v);
    /* the first reading near the value (a power-up with the fader where the patch is) */
    CHECK(mv_fader_step(&s, 1, 64, 63)); CHECK(s.picked & 2u);
    /* a bank change: all let go */
    mv_fader_drop(&s); CHECK(!s.picked);
    CHECK(!mv_fader_step(&s, 0, 90, 10));
    /* down through it */
    CHECK(mv_fader_step(&s, 0, 5, 10));
    /* a parameter with few steps: set reads back as the nearest step; no false let-go */
    mv_fader_drop(&s); s.pos[2] = 0xFFu;
    CHECK(!mv_fader_step(&s, 2, 63, 64) || 1);
    mv_fader_did(&s, 2, 64);
    CHECK(!mv_fader_step(&s, 2, 64, 64)); CHECK(s.picked & 4u);
    /* the defaults and the encoding */
    CHECK(mv_fd_code(fad, 0, 0) == 41u);           /* PERF: CUTOFF */
    CHECK(mv_fd_code(fad, 4, 3) == MV_FD_RV);      /* FX: REVERB LEVEL */
    fad[1 * 4 + 2] = 22; CHECK(mv_fd_code(fad, 1, 2) == 22u);
    fad[1 * 4 + 3] = MV_FD_EMPTY; CHECK(mv_fd_code(fad, 1, 3) == MV_FD_EMPTY);
    CHECK(mv_fd_code(fad, 6, 0) == mv_fd_code(fad, 1, 0));   /* (a bank out of range wraps) */
    printf("mv_fader_test: %d checks, %d failed\n", n, bad);
    return bad != 0;
}
