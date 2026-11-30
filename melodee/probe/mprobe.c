/* SPDX-License-Identifier: GPL-3.0-only */
/* PROBE: M1 of claude/jt80x0-melodee-module-proposal-2026-11-30.md. A throwaway Melodee synth module that measures
 * what JT-80x0 will get as a module on the FM-1:
 *   - ROOM: the largest working memory one part can take now (host part_mem), in KB. Found in block() (the audio
 *     interrupt, every block, silent or not: firmware voice.c), one allocation try per block: doubling from 1 KB
 *     until one fails, then halving the gap down to PROBE_STEP bytes (about 20 tries, about 15 ms). The memory is
 *     then given back down to HOLD.
 *   - HOLD: what the part keeps after the probe, so another track's PROBE measures the room left beside it (as a
 *     JT-80x0 part would hold its delay and Multi-FX lines).
 *   - HARM: harmonics per voice (1..16), the CPU load to read on GLO > SYSTEM with a chord held (8 voices).
 * Pages: E1 RUN (change it: probe again), E2 ROOM (written by the module: read only), E3 HOLD KB, E4 HARM.
 * Note: an allocation that fails makes Melodee drop its undo histories (step, load, song, record undo; resources.c
 * resource_get), as it does for any engine short of memory. Projects and sounds are not touched.
 *     python3 /mnt/c/GitHub/melodee-module-sdk/mod_build.py mprobe.c -o mprobe.mmod */
#include "mod_sdk.h"

#define PROBE_STEP 256u                          /* the answer's resolution, bytes */
#define PROBE_FIRST 1024u                        /* the first try */
#define PROBE_MAX (1024u * 1024u)                /* never asks for more (the FM-1 has less SRAM in all) */
#define ROOM_KB_MAX 32767                        /* E2's range (an int16 parameter) */
#define HOLD_KB_MAX 255
#define HARM_MAX 16

enum { PE_RUN, PE_ROOM, PE_HOLD, PE_HARM };      /* E1..E4 */
enum { ST_START, ST_GROW, ST_HALVE, ST_DONE };

typedef struct {                                 /* one part's probe (statics: 4 x 20 B of the 4 KB .bss) */
    uint32_t lo, hi;                             /* lo: taken (0: none yet), hi: refused (0: none yet) */
    uint32_t room;                               /* the answer, bytes (a multiple of PROBE_STEP) */
    int16_t run;                                 /* E1 when this probe started */
    uint8_t state, seen;                         /* ST_*; seen: run is valid */
    uint32_t held;                               /* bytes this part holds now (0: none) */
} probe_t;
static probe_t probe[MOD3_NPART];

/* 1/h in Q15 and 32767 / (1 + 1/2 + .. + 1/n): harmonic h's level and the sum's normalisation (n = HARM) */
static const int16_t RECIP_Q15[HARM_MAX + 1] = {
    0, 32767, 16384, 10923, 8192, 6554, 5461, 4681, 4096, 3641, 3277, 2979, 2731, 2521, 2341, 2185, 2048};
static const int16_t NORM_Q15[HARM_MAX + 1] = {
    0, 32767, 21845, 17873, 15728, 14351, 13374, 12637, 12056, 11583, 11187, 10850, 10559, 10304, 10077, 9875, 9692};

static uint32_t hold_bytes(const mod_part_v3 *t)
{
    return (uint32_t)md_clamp(md_e(t)[PE_HOLD], 0, HOLD_KB_MAX) * 1024u;
}

/* keep exactly `bytes` (0: none), within the room found */
static void probe_settle(const mod_part_v3 *t, probe_t *q)
{
    uint32_t want = hold_bytes(t);
    if (want > q->room)
        want = q->room;
    if (want != q->held) {
        mh->part_mem(t->index, want);            /* (0: gives the block back; else the same or a new, zeroed block) */
        q->held = want;
    }
}

/* one allocation try: 1 taken */
static int probe_try(const mod_part_v3 *t, uint32_t bytes)
{
    volatile uint32_t *p = (volatile uint32_t *)mh->part_mem(t->index, bytes);
    if (!p)
        return 0;
    p[0] = 0x50524F42u;                          /* "PROB": the first and last words are writable */
    p[bytes / 4u - 1u] = 0x50524F42u;
    return p[0] == 0x50524F42u && p[bytes / 4u - 1u] == 0x50524F42u;
}

static void probe_block(mod_part_v3 *t)
{
    probe_t *q;
    int16_t run = md_e(t)[PE_RUN];
    uint32_t mid;
    if (t->index >= MOD3_NPART)
        return;
    q = &probe[t->index];
    if (!q->seen || run != q->run) {             /* first block, or E1 moved: start again */
        q->seen = 1;
        q->run = run;
        q->state = ST_START;
    }
    switch (q->state) {
    case ST_START:
        q->lo = q->hi = q->room = 0;
        q->held = 0xFFFFFFFFu;                   /* (unknown while probing: settle sets it) */
        q->state = probe_try(t, PROBE_FIRST) ? ST_GROW : ST_DONE;
        if (q->state == ST_GROW)
            q->lo = PROBE_FIRST;
        break;
    case ST_GROW:                                /* double until a try fails or PROBE_MAX */
        if (q->lo >= PROBE_MAX) {
            q->hi = q->lo + PROBE_STEP;
            q->state = ST_HALVE;
        } else if (probe_try(t, q->lo * 2u)) {
            q->lo *= 2u;
        } else {
            q->hi = q->lo * 2u;
            q->state = ST_HALVE;
        }
        break;
    case ST_HALVE:                               /* lo taken, hi refused: halve the gap */
        if (q->hi - q->lo <= PROBE_STEP) {
            q->room = q->lo;
            q->state = ST_DONE;
            break;
        }
        mid = (q->lo + (q->hi - q->lo) / 2u) & ~(PROBE_STEP - 1u);
        if (mid <= q->lo)
            mid = q->lo + PROBE_STEP;
        if (probe_try(t, mid))
            q->lo = mid;
        else
            q->hi = mid;
        break;
    default:
        break;
    }
    if (q->state == ST_DONE) {
        probe_settle(t, q);
        t->p[MOD3_P_E0 + PE_ROOM] = (int16_t)md_clamp((int32_t)(q->room / 1024u), 0, ROOM_KB_MAX);
    }
}

static void probe_note_on(mod_part_v3 *t, mod_voice_v3 *v)
{
    (void)t;
    v->ph[0] = 0;
}

/* HARM sines at h x the pitch, 1/h each (a band-limited saw): HARM x the cost of DRONE's one */
static void probe_render(mod_part_v3 *t, mod_voice_v3 *v, int32_t *out, uint32_t n, const mod_vmod_v3 *m)
{
    uint32_t inc = m->inc, ph = v->ph[0], nh = (uint32_t)md_clamp(md_e(t)[PE_HARM], 1, HARM_MAX), i, h;
    if (inc && nh > 0x7FFFFFFFu / inc)           /* (no harmonic at or above Nyquist) */
        nh = 0x7FFFFFFFu / inc;
    if (!nh)
        nh = 1;
    for (i = 0; i < n; i++, ph += inc) {
        int32_t s = 0;
        for (h = 1; h <= nh; h++)
            s += (md_sine(ph * h) * RECIP_Q15[h]) >> 15;
        out[i] += md_voice_amp((s * NORM_Q15[nh]) >> 15, m, i);
    }
    v->ph[0] = ph;
}

static const mod_engine_v3 PROBE = {
    .name = "PROBE",
    .page_title = {"PROBE", "-"},
    .edit = {
        {"RUN", MOD3_F_INT, 0, 127, 0, 0, 0},
        {"ROOM", MOD3_F_INT, 0, ROOM_KB_MAX, 0, 0, "KB"},
        {"HOLD", MOD3_F_INT, 0, HOLD_KB_MAX, 0, 0, "KB"},
        {"HARM", MOD3_F_INT, 1, HARM_MAX, 1, 0, 0},
        {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0},
        {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0},
    },
    .npresets = 1,
    .knob = {MOD3_P_E0 + PE_RUN, MOD3_P_E0 + PE_HOLD, MOD3_P_E0 + PE_HARM, MOD3_P_E0 + PE_ROOM},
    .note_on = probe_note_on,
    .render = probe_render,
    .block = probe_block,
};

MOD3_IDENT("bk40", "jt-probe", "JPRB");
MOD3_PRESETS = {                                  /* name, category (8: OTHER), E1..E8, ATK DEC SUS REL, FENV, MONO */
    {"PROBE", 8, {0, 0, 0, 1, 0, 0, 0, 0}, {0, 64, 127, 20}, 0, 0},
};
MOD3_EXPORT(mod_probe) = {
    MOD3_SDK_HEAD,
    .engine = 0,
    .name = "PROBE",
    .npresets = 1,
    .eng = &PROBE,
};
