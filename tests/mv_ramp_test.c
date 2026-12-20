/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's automation ramps (Kris 19 Dec: claude/jt80x0-seq-cc-ramps-proposal-2026-12-19.md, 2a, recommendations;
 * mv_ramp.h): the shapes' values, finding a ramp's end (RAM and flash, round the loop, a CC's only point, a start
 * point gone), the table (open, replace, full, drop, LENGTH cut), and a track played through mv_seq with the main
 * loop's steps done here: a shaped point plays at its exact tick, a LIN / EXP / LOG ramp moves only on a new value
 * and ends on the next point's.
 *   cc -std=c99 -O2 -Wall -Wextra -Werror -Wdouble-promotion -Ifirmware/src tests/mv_ramp_test.c -o t && ./t */
#include <stdio.h>
#include <string.h>
#include "mv_seq.c"
#include "mv_ramp.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)
#define PT(t, cc, v) {(uint16_t)(t), (uint8_t)(cc), (uint8_t)(MV_SEQ_PT | (v))}

static struct { uint32_t cc, v; } ap[4096];
static uint32_t nap;
static void apply(void *ctx, uint32_t cc, uint32_t v)
{
    (void)ctx;
    if (nap < 4096u) { ap[nap].cc = cc; ap[nap].v = v; }
    nap++;
}

/* the sequencer, its emits, the main loop's steps (mvance.c auto_play / au_ramps) done after each tick */
#define BEAT 22050u
static mv_seq_t s;
static uint8_t set[MV_SQ_N];
static mv_ramp_tb_t tb;
static uint32_t last_v[128], pt_tick[64], npt;
static void emit(void *ctx, uint32_t part, uint32_t note, uint32_t vel)
{
    (void)ctx; (void)part;
    if (!(vel & MV_SEQ_PT)) return;
    if (npt < 64u) pt_tick[npt] = s.t[0].tick;
    npt++;
    last_v[note] = vel & 127u;                  /* (it lands, as auto_play's au_apply) */
    (void)mv_ramp_open(&tb, note, s.t[0].tick, vel & 127u);
}
static void loop_pass(void)
{
    const mv_seq_track_t *T = &s.t[0];
    uint32_t k, t1, v1;
    for (k = 0; k < MV_RAMP_N; k++) {
        mv_ramp_t *r = &tb.r[k];
        if (!r->used || !r->need) continue;
        if (!mv_ramp_find(T->ev, T->n, 0, 0, T->len, r->tick, r->cc, &t1, &v1)) r->used = 0;
        else (void)mv_ramp_end(r, t1, v1, T->len);
    }
    mv_ramp_run(&tb, (T->tick + T->len - 1u) % T->len, T->len, apply, 0);
}
static void play(const mv_seq_ev_t *ev, uint32_t n, uint32_t bars, uint32_t ticks)
{
    uint32_t k;
    for (k = 0; k < MV_SQ_N; k++) set[k] = MV_SQ_DEF[k];
    set[MV_SQ_LENUP] = set[MV_SQ_LENLO] = (uint8_t)bars;
    mv_seq_init(&s); mv_ramp_clear(&tb); nap = npt = 0;
    memcpy(s.t[0].ev, ev, n * sizeof *ev); s.t[0].n = (uint16_t)n;
    mv_seq_start(&s);
    for (k = 0; k < ticks; k++) { mv_seq_tick(&s, set, BEAT / MV_SEQ_PPQN + 1u, BEAT, ~0u, emit, 0); loop_pass(); }
}

int main(void)
{
    uint32_t t1 = 0, v1 = 0, k, ok, mono;
    /* 1. the shapes */
    CHECK(MV_RAMP_SHAPE(100) == MV_RAMP_STEP && MV_RAMP_SHAPE(101) == MV_RAMP_LIN && MV_RAMP_SHAPE(102) == MV_RAMP_EXP &&
          MV_RAMP_SHAPE(103) == MV_RAMP_LOG, "SHAPE: the tick's offset in its grid step");
    CHECK(mv_ramp_value(0, 127, 0, MV_RAMP_LIN) == 0u && mv_ramp_value(0, 127, MV_RAMP_ONE, MV_RAMP_LIN) == 127u,
          "LIN: its ends");
    CHECK(mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_LIN) == 64u, "LIN: half way 64 (%u)",
          mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_LIN));
    CHECK(mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_EXP) == 32u, "EXP: half way a quarter (%u)",
          mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_EXP));
    CHECK(mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_LOG) == 95u, "LOG: half way three quarters (%u)",
          mv_ramp_value(0, 127, MV_RAMP_ONE / 2u, MV_RAMP_LOG));
    CHECK(mv_ramp_value(127, 0, MV_RAMP_ONE / 4u, MV_RAMP_LIN) == 95u && mv_ramp_value(127, 0, MV_RAMP_ONE, MV_RAMP_EXP) == 0u,
          "down: LIN a quarter (%u), EXP its end", mv_ramp_value(127, 0, MV_RAMP_ONE / 4u, MV_RAMP_LIN));
    CHECK(mv_ramp_value(40, 90, MV_RAMP_ONE / 2u, MV_RAMP_STEP) == 40u, "STEP: holds");
    for (k = 0, ok = 1; k <= MV_RAMP_ONE; k += 64u) {
        uint32_t a = mv_ramp_value(0, 127, k, MV_RAMP_EXP), b = mv_ramp_value(0, 127, k, MV_RAMP_LIN),
                 c = mv_ramp_value(0, 127, k, MV_RAMP_LOG);
        if (a > b || b > c || c > 127u) ok = 0;
    }
    CHECK(ok, "EXP <= LIN <= LOG all the way, in range");

    /* 2. finding the end */
    {
        static const mv_seq_ev_t ev[] = { {0, 60, 100}, PT(8, 74, 10), PT(101, 74, 20), PT(104, 71, 5),
                                          {190, 60, 0}, PT(200, 74, 30), PT(400, 74, 99) };
        CHECK(mv_ramp_find(ev, 7, 0, 0, 384, 101, 74, &t1, &v1) == 1 && t1 == 200u && v1 == 30u, "RAM: the next on the CC");
        CHECK(mv_ramp_find(ev, 7, 0, 0, 384, 200, 74, &t1, &v1) == 1 && t1 == 8u && v1 == 10u,
              "RAM: the last one ramps round the loop to the first (the one past LENGTH not in it)");
        CHECK(mv_ramp_find(ev, 7, 0, 0, 384, 104, 71, &t1, &v1) == 0, "the CC's only point: no ramp");
        CHECK(mv_ramp_find(ev, 7, 0, 0, 384, 102, 74, &t1, &v1) == 0, "a start point not there: no ramp");
    }
    {
        static const uint8_t rom[] = {
            0u << 1 | 1u, 60u | 128u, 90u,      /* tick 0: note-on 60 */
            9u << 1 | 1u, 74u, 128u | 33u,      /* tick 9: point 74 = 33 (LIN) */
            (87u << 1 | 1u) | 128u, 1u, 74u, 128u | 77u,   /* tick 96 (a 2-byte varint): point 74 = 77 */
            40u << 1 | 0u, 60u };               /* tick 136: off */
        CHECK(mv_ramp_find(0, 0, rom, sizeof rom, 384, 9, 74, &t1, &v1) == 1 && t1 == 96u && v1 == 77u, "flash: the next");
        CHECK(mv_ramp_find(0, 0, rom, sizeof rom, 384, 96, 74, &t1, &v1) == 1 && t1 == 9u && v1 == 33u, "flash: round");
    }

    /* 3. the table */
    mv_ramp_clear(&tb);
    CHECK(mv_ramp_open(&tb, 74, 100, 50) == 0, "a STEP point opens nothing");
    CHECK(mv_ramp_open(&tb, 74, 101, 50) == 1 && tb.r[0].t0 == 100u && tb.r[0].need, "LIN opens, from its grid line");
    CHECK(mv_ramp_open(&tb, 74, 203, 60) == 1 && tb.r[0].used && tb.r[0].shape == MV_RAMP_LOG && !tb.r[1].used,
          "the CC's next shaped point replaces its ramp");
    CHECK(mv_ramp_open(&tb, 74, 300, 60) == 0 && !tb.r[0].used, "a STEP point ends the CC's ramp");
    for (k = 0, ok = 1; k < MV_RAMP_N; k++) ok &= (uint32_t)mv_ramp_open(&tb, 10u + k, 1, 0);
    CHECK(ok && mv_ramp_open(&tb, 90, 1, 0) == 0, "MV_RAMP_N at once; one more stays a STEP");
    mv_ramp_drop(&tb, 12); CHECK(!tb.r[2].used && tb.r[3].used, "drop: that CC only");
    mv_ramp_clear(&tb); (void)mv_ramp_open(&tb, 74, 101, 0);
    CHECK(mv_ramp_end(&tb.r[0], 100, 127, 384) == 0 && !tb.r[0].used, "an end in its own grid step: dropped");
    (void)mv_ramp_open(&tb, 74, 301, 0);
    CHECK(mv_ramp_end(&tb.r[0], 13, 127, 384) == 1 && tb.r[0].dur == 96u, "an end round the loop: 300 -> 12 in 384 (%u)",
          tb.r[0].dur);
    nap = 0; mv_ramp_run(&tb, 100, 200, apply, 0);
    CHECK(!tb.r[0].used && nap == 0u, "LENGTH cut below its start: dropped, nothing applied");

    /* 4. played: 1 bar, CUTOFF LIN 0 -> 127 from tick 1 (grid 0) to tick 192, then a STEP back at 288 */
    {
        static const mv_seq_ev_t ev[] = { PT(1, 74, 0), PT(192, 74, 127), PT(288, 74, 20) };
        play(ev, 3, 1, 384);
        CHECK(npt == 3u && pt_tick[0] == 1u && pt_tick[1] == 192u, "the shaped point plays at its exact tick (%u)",
              pt_tick[0]);
        for (k = 1, mono = 1; k < nap && k < 4096u; k++) if (ap[k].v <= ap[k - 1u].v || ap[k].cc != 74u) mono = 0;
        CHECK(nap >= 100u && nap <= 127u && mono, "LIN: a new value only, rising (%u applied)", nap);
        CHECK(nap && ap[nap - 1u].v >= 124u && last_v[74] == 20u, "it ends at the next point (%u), the STEP lands",
              nap ? ap[nap - 1u].v : 0u);
        CHECK(!tb.r[0].used, "no ramp left after the next point");
    }
    /* 5. EXP and LOG over 96 ticks: below / above the line at half way */
    {
        static mv_seq_ev_t ev[] = { PT(2, 74, 0), PT(96, 74, 96) };
        uint32_t half;
        play(ev, 2, 1, 50);
        half = last_v[74];
        for (k = 0; k < nap; k++) half = ap[k].v;
        CHECK(half >= 20u && half <= 30u, "EXP: slow start, about a quarter (%u at half way; LIN 48)", half);
        ev[0].tick = 3; play(ev, 2, 1, 50);
        for (k = 0, half = 0; k < nap; k++) half = ap[k].v;
        CHECK(half >= 66u && half <= 76u, "LOG: fast start, about three quarters (%u at half way)", half);
    }
    /* 6. the last point ramps round the loop to the first */
    {
        static const mv_seq_ev_t ev[] = { PT(0, 74, 100), PT(289, 74, 0) };
        play(ev, 2, 1, 384 + 1);
        CHECK(nap && ap[nap - 1u].v >= 95u && ap[0].v <= 5u, "round the loop: 0 back up to 100 (%u .. %u)",
              nap ? ap[0].v : 0u, nap ? ap[nap - 1u].v : 0u);
    }
    printf("mv_ramp_test: %d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
