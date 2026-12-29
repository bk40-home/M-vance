/* SPDX-License-Identifier: GPL-3.0-only */
/* mv_arp (Skiff's arp, firmware/src/mv_arp.c): every mode's order against Skiff's own description (mv_arp.h), the
 * step length from RATE and the tempo, GATE, SWING, CHANCE, HOLD (the latch), ORDER, and CHORD.
 *   cc -std=c99 -O2 -Wall -Ifirmware/src tests/mv_arp_test.c -o mv_arp_test && ./mv_arp_test */
#include <stdio.h>
#include <string.h>
#include "mv_arp.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)

#define BEAT 22050u                             /* 120 BPM at 44.1 kHz */
static mv_arp_t a;
static uint8_t set[MV_ARP_N];
static uint32_t ons[64], onat[64], non, offs, last_off_at, now;   /* now: samples since the last reset() */

/* run ms of 16-frame ticks, noting each note-on (and when) and each note-off */
static void run(uint32_t frames)
{
    uint32_t k, i, n, t = now;
    uint16_t ev[MV_ARP_EVMAX];
    for (k = 0; k < frames; k += 16u, t += 16u) {
        n = mv_arp_tick(&a, set, 16, BEAT, ev);
        CHECK(n <= MV_ARP_EVMAX, "events in a tick: %u", n);
        for (i = 0; i < n; i++) {
            if (ev[i] >> 15) { if (non < 64u) { ons[non] = ev[i] >> 7 & 127u; onat[non] = t; } non++; }
            else { offs++; last_off_at = t; }
        }
    }
    now = t;
}
static void reset(uint32_t mode)
{
    uint16_t ev[MV_ARP_EVMAX];
    uint32_t k;
    for (k = 0; k < MV_ARP_N; k++) set[k] = MV_ARP_DEF[k];
    set[MV_ARP_ON] = 1; set[MV_ARP_MODE] = (uint8_t)mode;
    mv_arp_stop(&a, ev);
    mv_arp_init(&a);
    non = 0; offs = 0; now = 0;
}
static void keys(const uint8_t *n, uint32_t c) { uint32_t i; for (i = 0; i < c; i++) mv_arp_key(&a, set, n[i], 1); }
static int seq(const uint8_t *want, uint32_t c)
{
    uint32_t i;
    if (non < c) return 0;
    for (i = 0; i < c; i++) if (ons[i] != want[i]) return 0;
    return 1;
}
static void show(const char *what) { uint32_t i; printf("  %s:", what); for (i = 0; i < non && i < 12u; i++) printf(" %u", ons[i]); printf("\n"); }

int main(void)
{
    static const uint8_t CEG[3] = {60, 64, 67}, GCE[3] = {67, 60, 64};
    const uint32_t step = BEAT / 4u;            /* 1/16 at 120 BPM: 5512 samples */
    /* the modes, C E G held (pressed G C E, to see NOTE vs PLAYED), 1 octave, 9 steps */
    static const struct { uint32_t mode; uint8_t want[9]; const char *name; } M[] = {
        {MV_AM_UP, {60, 64, 67, 60, 64, 67, 60, 64, 67}, "UP"},
        {MV_AM_DN, {67, 64, 60, 67, 64, 60, 67, 64, 60}, "DN"},
        {MV_AM_UPDN, {60, 64, 67, 64, 60, 64, 67, 64, 60}, "UPDN"},
        {MV_AM_DNUP, {67, 64, 60, 64, 67, 64, 60, 64, 67}, "DNUP"},
        {MV_AM_ORD, {60, 64, 67, 60, 64, 67, 60, 64, 67}, "ORD (sorted with ORDER NOTE)"},
        {MV_AM_REPEAT, {64, 64, 64, 64, 64, 64, 64, 64, 64}, "REPEAT (the last pressed)"},
        {MV_AM_UP8, {60, 64, 67, 72, 60, 64, 67, 72, 60}, "UP+8"},
        {MV_AM_CONV, {60, 67, 64, 60, 67, 64, 60, 67, 64}, "CONV"},
        {MV_AM_DIVG, {64, 67, 60, 64, 67, 60, 64, 67, 60}, "DIVG"},
        {MV_AM_PINKY, {60, 67, 64, 67, 60, 67, 64, 67, 60}, "PINKY"},
        {MV_AM_THUMB, {60, 64, 60, 67, 60, 64, 60, 67, 60}, "THUMB"},
    };
    uint32_t m, i;
    for (m = 0; m < sizeof M / sizeof M[0]; m++) {
        reset(M[m].mode);
        keys(GCE, 3);
        run(step * 9u - 100u);                  /* 9 steps (the first at once) */
        CHECK(non == 9u && seq(M[m].want, 9), "%s", M[m].name);
        if (non != 9u || !seq(M[m].want, 9)) show(M[m].name);
    }
    /* ORDER PLAYED: UP plays them as pressed */
    reset(MV_AM_UP); set[MV_ARP_ORDER] = 1; keys(GCE, 3); run(step * 3u - 100u);
    CHECK(seq(GCE, 3), "ORDER PLAYED: as pressed");
    /* OCTAVE 2: C E G C' E' G' */
    {
        static const uint8_t W[6] = {60, 64, 67, 72, 76, 79};
        reset(MV_AM_UP); set[MV_ARP_OCT] = 2; keys(CEG, 3); run(step * 6u - 100u);
        CHECK(non == 6u && seq(W, 6), "OCTAVE 2: up two octaves");
    }
    /* timing: 1/16 at 120 BPM = 5512 samples, to the 16-frame tick; GATE 64 = half a step */
    reset(MV_AM_UP); keys(CEG, 3); run(step * 4u);
    CHECK(onat[0] == 0u, "the first key fires at once");
    for (i = 1; i < 4u; i++)
        CHECK(onat[i] - onat[i - 1u] + 16u > step && onat[i] - onat[i - 1u] < step + 16u, "1/16 step %u: %u samples",
              i, onat[i] - onat[i - 1u]);        /* (a tick more or less: the tempo is held below) */
    /* RATE 8T: a third of a beat */
    reset(MV_AM_UP); set[MV_ARP_RATE] = 4; keys(CEG, 3); run(BEAT);
    CHECK(onat[1] - onat[0] >= BEAT / 3u && onat[1] - onat[0] < BEAT / 3u + 16u, "8T: %u", onat[1] - onat[0]);
    /* GATE: the note ends GATE / 128 into its step */
    reset(MV_AM_UP); set[MV_ARP_GATE] = 32; keys(CEG, 1); run(step / 2u);
    CHECK(offs == 1u && last_off_at >= step / 4u && last_off_at < step / 4u + 32u, "GATE 32: off at %u", last_off_at);
    /* SWING 100: a pair of steps keeps its length; AS SKIFF'S ENGINE DOES IT, the first step of a pair is the SHORT
     * one (it compares with the step count after its increment: the off-beats come early), though Skiff's own arp
     * graph draws them late (normal swing). Kept as Skiff's, flagged (fm1-port delivery): the fix is one sign */
    reset(MV_AM_UP); set[MV_ARP_SWING] = 100; keys(CEG, 3); run(step * 5u);
    {
        uint32_t s1 = onat[1] - onat[0], s2 = onat[2] - onat[1];
        CHECK(s1 < step && s2 > step && s1 + s2 >= 2u * step && s1 + s2 < 2u * step + 32u, "SWING: %u %u", s1, s2);
    }
    /* a held chord keeps the tempo (Kris 29 Dec): each step at its place on an exact beat, 4.5 minutes, every RATE, with
     * and without SWING: never early by a sample or more, never a tick late */
    {
        static const uint32_t B[4] = {22050u, 19894u, 15206u, 21654u};   /* 120, 133, 174 BPM; 133 at 48 kHz (VIBE) */
        static const uint8_t DEN[6] = {1, 2, 4, 8, 3, 6};
        uint32_t b, r, sw, t, n, k, bad, w;
        for (b = 0; b < 4u; b++) for (r = 0; r < MV_ARP_NRATE; r++) for (sw = 0; sw <= 100u; sw += 100u) {
            uint16_t ev[MV_ARP_EVMAX];
            uint64_t num = 0; int32_t worst = 0;
            reset(MV_AM_UP); set[MV_ARP_RATE] = (uint8_t)r; set[MV_ARP_SWING] = (uint8_t)sw; keys(CEG, 1);
            for (t = 0, k = 0, bad = 0; t < 270u * 44100u && !bad; t += 16u) {
                n = mv_arp_tick(&a, set, 16, B[b], ev);
                for (i = 0; i < n; i++) if (ev[i] >> 15) {
                    uint32_t den = r < 6u ? DEN[r] : 1u, mul = r < 6u ? 1u : 1u << (r - 5u), p = B[b] * mul / den;
                    int32_t want = (int32_t)(num / den) - ((k & 1u) ? (int32_t)(sw * p / 250u) : 0), late = (int32_t)t - want;
                    if (late < 0 || late > 16) { bad++; worst = late; }
                    num += (uint64_t)B[b] * mul; k++;
                }
            }
            w = t / 44100u;
            CHECK(!bad, "tempo: beat %u RATE %u SWING %u: step %u is %d samples off (%u s in)", B[b], r, sw, k, worst, w);
        }
    }
    /* RATE, the tempo and SWING turned in the middle of a step: the next note at once if its time is past, the one after a
     * whole step on, no burst; START: step 1 at once, and a whole step after it */
    {
        static const struct { uint8_t r0, r1, sw; uint32_t b0, b1, at, step; const char *name; } T[] = {
            {0, 3, 0, 22050u, 22050u, 18000u, 2756u, "RATE 1/4 to 1/32"},
            {9, 3, 0, 22050u, 22050u, 100000u, 2756u, "RATE 4BAR to 1/32"},
            {2, 2, 0, 44100u, 11025u, 9600u, 2756u, "60 to 240 BPM"},
            {2, 2, 100, 22050u, 22050u, 4000u, 5512u + 2204u, "SWING 0 to 100"},
        };
        uint32_t k, t, n, c, at[3];
        uint16_t ev[MV_ARP_EVMAX];
        for (k = 0; k < sizeof T / sizeof T[0]; k++) {
            reset(MV_AM_UP); set[MV_ARP_RATE] = T[k].r0; keys(CEG, 3);
            for (t = 0, c = 0; c < 3u && t < 400000u; t += 16u) {
                if (t >= T[k].at) { set[MV_ARP_RATE] = T[k].r1; set[MV_ARP_SWING] = T[k].sw; }
                n = mv_arp_tick(&a, set, 16, t >= T[k].at ? T[k].b1 : T[k].b0, ev);
                for (i = 0; i < n; i++) if (ev[i] >> 15 && c < 3u) at[c++] = t;
            }
            CHECK(c == 3u && at[0] == 0u && at[1] == T[k].at && at[2] - at[1] >= T[k].step && at[2] - at[1] < T[k].step + 16u,
                  "%s in a step: notes at %u %u %u", T[k].name, at[0], at[1], at[2]);
        }
        reset(MV_AM_UP); keys(CEG, 3); run(8000u); mv_arp_restart(&a); non = 0; run(step + 32u);
        CHECK(non == 2u && ons[0] == 60u && onat[0] == 8000u && onat[1] - onat[0] >= step && onat[1] - onat[0] < step + 16u,
              "START: step 1 at once, the next a step on (%u notes, %u, %u)", non, onat[0], onat[1]);
    }
    /* SYNC BEAT (mv_arp_grid, Kris 29 Dec 2026): ticks of 230 samples (120 BPM: 229.7), 16 at a time, as the engine calls it */
    {
#define GRID(from, to) do { uint32_t t_, i_, n_; uint16_t ev_[MV_ARP_EVMAX]; for (t_ = (from) * 15u; t_ < (to) * 15u; t_++) { \
        n_ = mv_arp_grid(&a, set, 16, BEAT, t_ / 15u, ev_); \
        for (i_ = 0; i_ < n_; i_++) if (ev_[i_] >> 15 && non < 64u) { ons[non] = ev_[i_] >> 7 & 127u; onat[non++] = t_ / 15u; } } } while (0)
        static const uint16_t P[MV_ARP_NRATE] = {96, 48, 24, 12, 32, 16, 192, 384, 768, 1536};
        uint32_t r, g, late;
        for (r = 0; r < MV_ARP_NRATE; r++) {
            const uint32_t p = P[r];
            g = p / 2u < 12u ? p / 2u : 12u;
            for (late = 0; late <= g + 1u; late++) {   /* a key that much after a step's start */
                const uint32_t at = p + late, first = late <= g ? at : 2u * p;
                reset(MV_AM_UP); set[MV_ARP_RATE] = (uint8_t)r;
                GRID(0u, at); keys(CEG, 3); GRID(at, 5u * p);
                CHECK(non >= 3u && ons[0] == 60u && onat[0] == first && ons[1] == 64u && onat[1] == (late <= g ? 2u : 3u) * p &&
                      onat[2] == onat[1] + p, "grid: RATE %u, a key %u ticks late: %u notes at %u %u %u", r, late, non, onat[0], onat[1], onat[2]);
            }
            reset(MV_AM_UP); set[MV_ARP_RATE] = (uint8_t)r;    /* a little early: with the step, once */
            GRID(0u, p - 1u); keys(CEG, 3); GRID(p - 1u, 2u * p);
            CHECK(non == 1u && onat[0] == p, "grid: RATE %u, a key a tick early: %u notes, at %u", r, non, onat[0]);
        }
        reset(MV_AM_UP); keys(CEG, 3); GRID(0u, 96u); GRID(0u, 25u);    /* a one-beat loop */
        CHECK(non == 6u && onat[4] == 0u && ons[4] == 64u && onat[5] == 24u, "grid: a loop: step 1 again on its first tick (%u notes)", non);
        reset(MV_AM_UP); set[MV_ARP_RATE] = 7; keys(CEG, 3); GRID(0u, 384u); GRID(0u, 10u);
        CHECK(non == 2u, "grid: 1/1 in a one-bar loop: a note each time round (%u)", non);
        reset(MV_AM_UP); keys(CEG, 3); GRID(0u, 30u); GRID(110u, 121u);
        CHECK(non == 3u && onat[2] == 120u, "grid: a jump into the middle of a step: the next step (%u notes, %u)", non, onat[2]);
        reset(MV_AM_UP); keys(CEG, 3); GRID(0u, 26u); set[MV_ARP_RATE] = 1; GRID(26u, 97u);
        CHECK(non == 4u && onat[2] == 48u && onat[3] == 96u, "grid: RATE turned: on its next step (%u notes)", non);
        reset(MV_AM_UP); set[MV_ARP_SWING] = 100; keys(CEG, 3); GRID(0u, 49u);
        CHECK(non == 3u && onat[1] == 15u && onat[2] == 48u, "grid: SWING 100: the pairs keep the beat (%u %u)", onat[1], onat[2]);
        {   /* bar 1 still to come: waits, then plays with it. Stopped: runs on by itself, a step after the last */
            uint16_t ev[MV_ARP_EVMAX];
            uint32_t k, n = 0;
            reset(MV_AM_UP); keys(CEG, 3);
            for (k = 0; k < 100u; k++) n += mv_arp_grid(&a, set, 16, BEAT, ~0u, ev);
            CHECK(n == 0u, "grid: no note before the first pulse");
            GRID(0u, 30u);
            CHECK(non == 2u && onat[0] == 0u, "grid: then with bar 1");
            non = 0; now = 0; run(6u * step);
            CHECK(non == 6u && onat[0] < step && onat[1] - onat[0] >= step - 16u && onat[1] - onat[0] <= step + 16u,
                  "the sequencer stopped: the arp runs on (%u notes, %u %u)", non, onat[0], onat[1]);
        }
    }
    /* CHANCE 0: nothing plays (rand & 127 <= 0 one time in 128: allow it) */
    reset(MV_AM_UP); set[MV_ARP_CHANCE] = 0; keys(CEG, 3); run(step * 64u);
    CHECK(non <= 3u, "CHANCE 0: %u notes in 64 steps", non);
    /* keys up: the arp stops (no HOLD), its note ends */
    reset(MV_AM_UP); keys(CEG, 3); run(step * 2u);
    for (i = 0; i < 3u; i++) mv_arp_key(&a, set, CEG[i], 0);
    non = 0; run(step * 4u);
    CHECK(non == 0u && a.note == 0u, "keys up: no more notes");
    /* HOLD: the notes stay after the keys go up; a new chord replaces them */
    reset(MV_AM_UP); set[MV_ARP_HOLD] = 1; keys(CEG, 3); run(step);
    for (i = 0; i < 3u; i++) mv_arp_key(&a, set, CEG[i], 0);
    non = 0; run(step * 3u);
    CHECK(non == 3u, "HOLD: still playing after the keys go up (%u notes)", non);
    mv_arp_key(&a, set, 50, 1);
    CHECK(a.nheld == 1u && a.held[0] == 50u, "HOLD: a new key with none down replaces the chord");
    mv_arp_key(&a, set, 53, 1);
    CHECK(a.nheld == 2u, "HOLD: keys pressed together add up");
    mv_arp_key(&a, set, 50, 0); mv_arp_key(&a, set, 53, 0);
    set[MV_ARP_HOLD] = 0; run(16);
    CHECK(a.nheld == 0u, "HOLD off with no key down: the latch lets go");
    /* CHORD: the held notes together, an octave up each step through OCTAVE 2 */
    reset(MV_AM_CHORD); set[MV_ARP_OCT] = 2; keys(CEG, 3); run(step + 100u);   /* just past the 2nd chord: sounding */
    {
        static const uint8_t W[6] = {60, 64, 67, 72, 76, 79};
        CHECK(non == 6u && seq(W, 6), "CHORD: C E G, then an octave up");
    }
    /* stop: the sounding notes end and nothing is held */
    {
        uint16_t ev[MV_ARP_EVMAX];
        uint32_t n = mv_arp_stop(&a, ev);
        CHECK(n == 3u && a.nheld == 0u && a.note == 0u, "stop: 3 chord notes off (%u), nothing held", n);
    }
    /* WALK: steps of one, inside the list */
    reset(MV_AM_WALK); keys(CEG, 3); run(step * 20u);
    for (i = 1; i < non && i < 20u; i++) {
        int32_t d = (int32_t)ons[i] - (int32_t)ons[i - 1u];
        CHECK(d == 4 || d == -4 || d == 3 || d == -3, "WALK: one place at a time (%d)", d);
    }
    printf("mv_arp_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
