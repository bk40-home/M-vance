/* SPDX-License-Identifier: GPL-3.0-only */
/* WT's PHASE and RAND (Kris 11 Dec 2026, warp stage 1: claude/jt80x0-wt-warp-phase-proposal-2026-12-09.md): bytes 241 /
 * 242, shared by both WT oscillators. Checks: FREE leaves the phases as they were (random from silence, running on
 * through a retrigger); PHASE sets a WT oscillator's start on every strike, steals and retriggers too, exactly; a
 * non-WT oscillator is never touched; RAND spreads the start within RAND / 128 of a cycle, each oscillator its own;
 * legato does not restart. And mv_patch_sanitize: an oscillator's WARP / AMOUNT cleared while its WAVE is not WT,
 * PHASE / RAND while neither is; the factory set's JP indicator bytes cleared when a program is copied. */
#include <stdio.h>
#include <string.h>
#include "mv_patch.c"
#include "mv_pitch.c"
#include "mv_osc.c"
#include "mv_env.c"
#include "mv_lfo.c"
#include "mv_filter.c"
#include "mv_fx.c"
#include "mv_reverb.c"
#include "mv_arp.c"
#include "mv_seq.c"
#include "mv_ramp.c"
#include "mv_lim.c"
#include "mv_voice.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)

static mv_engine_t e;
static int32_t buf[2 * 256];

static mv_voice_t *voice_of(uint32_t note)      /* the newest gated voice on note */
{
    mv_voice_t *best = 0;
    uint32_t v;
    for (v = 0; v < MV_NV; v++)
        if (e.v[v].gate && e.v[v].note == note && (!best || e.v[v].age > best->age)) best = &e.v[v];
    return best;
}
static mv_voice_t *on(uint32_t note) { mv_engine_note_on(&e, note, 100); mv_ev_drain(&e); return voice_of(note); }
static void render_ms(uint32_t ms) { uint32_t b; for (b = 0; b < ms * 44100u / 1000u / 256u; b++) mv_engine_render(&e, buf, 256); }
static void quiet(void) { uint32_t n; for (n = 0; n < 128; n++) mv_engine_note_off(&e, n); render_ms(3000); }

#define PH(v) ((uint32_t)((v) - 1u) * 35791394u)   /* PHASE byte v -> Q32 (3 degrees a step) */

int main(void)
{
    mv_voice_t *p, *q;
    uint32_t i, a, b2, diff;
    mv_patch_t t;
    mv_engine_init(&e);
    e.patch.b[30] = MV_OSC1_WT; e.patch.b[33] = 1;   /* OSC1 WT, OSC2 SAW */
    e.patch.b[54] = 0; e.patch.b[57] = 0;            /* AMP ATTACK 0, RELEASE 0 */

    /* FREE: two notes from silence start at different (random) phases; a retrigger of a sounding voice runs on */
    e.patch.b[241] = 0; e.patch.b[242] = 0;
    p = on(60); a = p->o1.ph;
    quiet();
    p = on(60); CHECK(p->o1.ph != a, "FREE: from silence, a new random phase");
    e.patch.b[71] = 1;                               /* MONO: the next note retriggers the sounding voice */
    render_ms(20); a = p->o1.ph;
    q = on(62); CHECK(q == p && q->o1.ph == a, "FREE: a retrigger runs on (%08x vs %08x)", q ? q->o1.ph : 0, a);
    quiet(); e.patch.b[71] = 0;

    /* PHASE 90 degrees (byte 31), RAND 0: every strike exactly there; OSC2 (SAW) untouched */
    e.patch.b[241] = 31; e.patch.b[242] = 0;
    CHECK(PH(31) >> 24 == 0x3Fu || PH(31) >> 24 == 0x40u, "PHASE 31 is a quarter cycle (%08x)", PH(31));
    for (i = 0; i < 5; i++) {
        p = on(48 + i);
        CHECK(p && p->o1.ph == PH(31), "PHASE: note %u starts at %08x (%08x)", 48 + i, PH(31), p ? p->o1.ph : 0);
    }
    quiet();
    p = on(60); b2 = p->age * 2654435761u * 2246822519u;   /* strike's own random phase for OSC2, from silence */
    CHECK(p->o2.ph == b2, "PHASE: OSC2 (SAW) keeps its own random start (%08x vs %08x)", p->o2.ph, b2);
    quiet();
    e.patch.b[71] = 1;                               /* MONO retrigger: PHASE restarts the sounding voice too */
    p = on(60); render_ms(20);
    q = on(64); CHECK(q == p && q->o1.ph == PH(31), "PHASE: a retrigger restarts (%08x)", q ? q->o1.ph : 0);
    e.patch.b[72] = 1;                               /* LEGATO: no strike, it runs on */
    render_ms(20); a = q->o1.ph;
    q = on(67); CHECK(q == p && q->o1.ph == a, "PHASE: legato runs on");
    quiet(); e.patch.b[71] = 0; e.patch.b[72] = 0;

    /* OSC2 on WT too: both start at PHASE with RAND 0 */
    e.patch.b[33] = MV_OSC2_WT;
    p = on(60); CHECK(p->o1.ph == PH(31) && p->o2.ph == PH(31), "PHASE: both WT oscillators");
    quiet();

    /* RAND 32: within 32/128 of a cycle above PHASE, different notes differ, the two oscillators differ */
    e.patch.b[242] = 32; diff = 0;
    for (i = 0; i < 16; i++) {
        p = on(40 + i);
        CHECK(p->o1.ph - PH(31) < 0x40000000u && p->o2.ph - PH(31) < 0x40000000u, "RAND 32: within a quarter cycle");
        if (p->o1.ph != p->o2.ph) diff++;
        if (i && p->o1.ph != a) diff += 100;
        a = p->o1.ph;
    }
    CHECK(diff >= 15 * 100 + 15, "RAND: notes differ and the oscillators differ (%u)", diff);
    quiet();
    /* RAND 127: anywhere: across 64 notes both halves of the cycle are hit */
    e.patch.b[242] = 127; a = 0;
    for (i = 0; i < 64; i++) { p = on(30 + i); a |= p->o1.ph >= 0x80000000u ? 2u : 1u; quiet(); }
    CHECK(a == 3u, "RAND 127: anywhere");

    /* sanitize: WT's six bytes */
    mv_patch_init(&t);
    t.b[30] = 5; t.b[33] = 1;                        /* SAW, SAW: a JP patch with its indicators set */
    t.b[236] = 1; t.b[237] = 1; t.b[238] = 1; t.b[239] = 1; t.b[241] = 1; t.b[242] = 1;
    CHECK(mv_patch_sanitize(&t) == 6 && !t.b[236] && !t.b[237] && !t.b[238] && !t.b[239] && !t.b[241] && !t.b[242],
          "sanitize: none WT: all six cleared");
    t.b[30] = MV_OSC1_WT; t.b[236] = 0; t.b[237] = 99; t.b[238] = 0; t.b[239] = 7; t.b[241] = 61; t.b[242] = 50;
    CHECK(mv_patch_sanitize(&t) == 1 && t.b[237] == 99 && !t.b[239] && t.b[241] == 61 && t.b[242] == 50,
          "sanitize: OSC1 WT keeps its own and PHASE / RAND, clears OSC2's");
    t.b[30] = 5; t.b[33] = MV_OSC2_WT; t.b[239] = 7;
    CHECK(mv_patch_sanitize(&t) == 1 && !t.b[237] && t.b[239] == 7 && t.b[241] == 61, "sanitize: OSC2 WT likewise");
    t.b[241] = 121;
    CHECK(mv_patch_sanitize(&t) == 1 && t.b[241] == 120, "sanitize: PHASE held to 120 (357 degrees)");

    printf("mv_wtphase_test: %d/%d checks passed\n", checks - fails, checks);
    return fails != 0;
}
