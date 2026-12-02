/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 as a Melodee synth module (ABI 3, Melodee 2.0): M2 of claude/jt80x0-melodee-module-proposal-2026-11-30.md.
 * The engine is JT-80x0's own (firmware/src and firmware/gen, copied flat into melodee/engine/ by melodee/build.sh),
 * built with MV_MELODEE (mv_build.h): one part, its voices, DISTORTION, TONE, MULTI-FX and DELAY (M4), no reverb or
 * limiters (Melodee's mixer and effects follow), no arp or sequencer (Melodee's own). The Multi-FX line is 16-bit and
 * the delay one line of MONO SHORT's 156 ms, both in the part's memory: every delay type plays as MONO SHORT, its time
 * held at 156 ms, the mid of L and R in (6a). TRIANGLE plays the FM-1's JvTRI morph from a smaller table (M3:
 * melodee/gen_jvtri.py, harmonics up to 40). How it sits in Melodee (3c, Kris 30 Nov):
 *   - The whole engine is the part's working memory (state(): jt_part_t, from Melodee's arena; zeroed when the part
 *     picks the synth, started at its first use).
 *   - Melodee's voices are its keys: note_on starts the JT note, a voice's gate closing (block()) ends it, and the
 *     Melodee voice lives on until the JT has finished that note's release (ownenv, done()). JT's own allocator and
 *     voice modes play the notes (Melodee's VOICE page stays POLY); render() adds nothing.
 *   - post() renders the engine for the block, MV_CTL frames at a time (a block that is not a multiple of MV_CTL
 *     carries the rest of its last MV_CTL to the next block: never a gap), and writes the part's stereo (host 5: L,
 *     and out = L + R; without it the mono mean).
 *   - The patch is the JP's 248 bytes (jt_schema.h: every parameter on pages by section, M5; host builds only, the
 *     image carries jt_ranges.h). block() copies it into the engine whenever its bytes change (a preset, an edit,
 *     Motion), sanitized there (jt_sanitize); the part's own copy is Melodee's. Signed values and the two-byte morph
 *     depths reach the pages through pget / pput (value - centre).
 *   - Presets: Melodee 2.0.0-beta.1 takes only a preset's first 160 bytes (JT_PRE; presets.c PST_PATCH_MAX) and keeps
 *     the rest of the part's patch. patch_changed (a preset picked: MOD3_PATCH_NEW, main loop) finds the preset by
 *     its fingerprint and writes its bytes past JT_PRE back (jt_tail_fix, gen_presets.py).
 *   - The part's mod wheel and pitch bend go to the engine every block (JP LFO2 MOD and the patch's BEND range).
 *     python3 <sdk>/mod_build.py melodee/jt80x0_module.c -o melodee/jt80x0.mmod   (melodee/build.sh does it all) */
#define DINGHY_MELODEE 1                         /* (mv_dsp.c: no hardware, no second core of its own) */
#define MV_MELODEE 1
#define MV_PARTS 1
#define MV_SEQ 0
#define MV_XFER 0
#define MV_DEBUG 0
#define MV_UI_KIT 0
#define MV_TRI_TABLE 1                           /* TRIANGLE: engine/mv_jvtri.h is melodee/jt_jvtri.h (build.sh) */
#define MV_DLY_MS 156u                           /* the delay line: MONO SHORT's top (M4, 6a) */
#define MV_POOL                                  /* the views as plain statics: the module's .bss (mv_fixed.h) */
#include "mod_sdk.h"
#include "mod_schema.h"
#include "engine/mv_dsp.c"
#include "jt_presets.h"
#include "jt_ranges.h"
#ifdef MOD_HOSTED                                /* the schema: the builder writes the SCHM chunk from the host build
                                                    (mod_dump.c); none of it goes in the image (M5, gen_schema.py) */
#include "jt_schema.h"
MOD3_SCHEMA(JT_SCHEMA);
#endif

#ifndef JT_OUT_Q15
#define JT_OUT_Q15 32768                         /* the engine's Q15 out to the part's samples (32768: as it is; Melodee's
                                                    one voice at full level is MOD3_VOICE_FS, 24000) */
#endif
#define JT_LIVE 0x3038544Au                      /* "JT80": the engine started */

typedef struct {
    mv_engine_t e;
    uint8_t seen[MV_PATCH_BYTES];                /* the part's patch as last copied in (0xFF: none yet) */
    int32_t q[2u * MV_CTL];                      /* stereo frames rendered past the last block */
    uint32_t live, nq;                           /* JT_LIVE once started; frames in q (< MV_CTL) */
    uint32_t told;                               /* 1: the engine's bytes past JT_PRE are a preset's the part's patch
                                                    has not got (jt_patch_in) */
    int16_t mline[MV_FX_MLEN];                   /* the Multi-FX line (Q13) */
    int16_t dline[MV_FX_DLEN];                   /* the delay line (Q13) */
    uint8_t vnote[MOD3_NVOICE], vgate[MOD3_NVOICE];   /* each Melodee voice's JT note, and whether it is still down */
} jt_part_t;

static int32_t jt_buf[2u * (MOD3_CTL + MV_CTL)]; /* a block's frames (one part at a time: the audio interrupt) */

/* the part's engine, started at its first use (its memory is zero whenever the part picks the synth) */
static jt_part_t *jt_of(const mod_part_v3 *t)
{
    jt_part_t *p = (jt_part_t *)md_part(t, sizeof(jt_part_t));
    uint32_t i;
    if (p && p->live != JT_LIVE) {
        mv_engine_init(&p->e);
        p->e.fx.ml = p->mline;                   /* (the lines: zero, as the part's memory comes) */
        p->e.fx.dl = p->dline;
        for (i = 0; i < MV_PATCH_BYTES; i++)
            p->seen[i] = 0xFFu;                  /* (bytes are 7-bit: the next look copies the patch in) */
        p->live = JT_LIVE;
    }
    return p;
}

/* FNV-1a of a patch's first JT_PRE bytes (gen_presets.py fnv) */
static uint32_t jt_fp(const uint8_t *b)
{
    uint32_t h = 2166136261u, i;
    for (i = 0; i < JT_PRE; i++)
        h = (h ^ b[i]) * 16777619u;
    return h;
}

/* a preset's bytes past JT_PRE back into patch p, when its first JT_PRE are a preset's (INIT's or a factory
 * program's): INIT's, then where that preset differs. 1 when it was one */
static int jt_tail_fix(uint8_t *p)
{
    uint32_t fp = jt_fp(p), k, i;
    for (k = 0; k < JT_NPRESETS; k++)
        if (JT_FP[k] == fp) {
            for (i = JT_PRE; i < MV_PATCH_BYTES; i++)
                p[i] = MV_PATCH_INIT[i];
            for (i = JT_TAIL_AT[k]; i < JT_TAIL_AT[k + 1u]; i++)
                p[JT_PRE + JT_TAIL[2u * i]] = JT_TAIL[2u * i + 1u];
            return 1;
        }
    return 0;
}

/* a parameter's value as stored (a pair: 0..254, the high byte first) / set it, held to its range (mv_patch.c's
 * mv_param_get / mv_param_set on jt_ranges.h: the module links none of MV_PARAMS) */
static int32_t jt_get(const uint8_t *b, uint32_t k)
{
    const uint8_t *r = JT_RANGE[k];
    return r[1] == 2u ? (int32_t)((uint32_t)b[r[0]] << 7 | b[r[0] + 1u]) : b[r[0]];
}
static void jt_set(uint8_t *b, uint32_t k, int32_t v)
{
    const uint8_t *r = JT_RANGE[k];
    v = md_clamp(v, r[2], r[3]);
    if (r[1] == 2u) {
        b[r[0]] = (uint8_t)((uint32_t)v >> 7);
        b[r[0] + 1u] = (uint8_t)((uint32_t)v & 0x7Fu);
    } else {
        b[r[0]] = (uint8_t)v;
    }
}

/* mv_patch_sanitize on jt_ranges.h: 7-bit bytes, a printable name, every parameter in its range */
static void jt_sanitize(uint8_t *b)
{
    uint32_t i;
    int32_t v;
    for (i = 0; i < MV_PATCH_BYTES; i++)
        if (b[i] > 0x7Fu) b[i] &= 0x7Fu;
    for (i = MV_NAME_OFF; i < MV_NAME_OFF + MV_NAME_LEN; i++)
        if (b[i] < 32u || b[i] > 125u) b[i] = ' ';
    for (i = 0; i < JT_NPARAM; i++) {
        v = jt_get(b, i);
        if (v < JT_RANGE[i][2] || v > JT_RANGE[i][3]) jt_set(b, i, v);
    }
}

/* the schema's MOD3_SK_CALL parameters (signed ones and pairs: id = the patch byte): value - centre */
static int32_t jt_pget(const mod_part_v3 *t, const uint8_t *patch, uint32_t id)
{
    (void)t;
    return id < MV_PATCH_BYTES && JT_AT[id] < JT_NPARAM ? jt_get(patch, JT_AT[id]) - JT_RANGE[JT_AT[id]][4] : 0;
}
static int jt_pput(mod_part_v3 *t, uint8_t *patch, uint32_t id, int32_t v)
{
    int32_t was;
    (void)t;
    if (id >= MV_PATCH_BYTES || JT_AT[id] >= JT_NPARAM)
        return 0;
    was = jt_get(patch, JT_AT[id]);
    jt_set(patch, JT_AT[id], v + JT_RANGE[JT_AT[id]][4]);
    return jt_get(patch, JT_AT[id]) != was;
}

/* the part's patch into the engine when its bytes changed (zeros: the part's synth is switching, nothing to take) */
static void jt_patch_in(const mod_part_v3 *t, jt_part_t *p)
{
    const uint8_t *src = mh->patch(t);
    uint32_t i, diff = 0, any = 0;
    if (!src)
        return;
    for (i = 0; i < MV_PATCH_BYTES; i++) {
        diff |= (uint32_t)(src[i] ^ p->seen[i]);
        any |= src[i];
    }
    if (!diff || !any)
        return;
    for (i = 0; i < MV_PATCH_BYTES; i++) {
        p->seen[i] = src[i];
        any = i < JT_PRE || src[i] == MV_PATCH_INIT[i] ? any : 0u;   /* (any: 0 once a byte past JT_PRE is not INIT's) */
    }
    for (i = 0; i < JT_PRE; i++)
        p->e.patch.b[i] = src[i];
    /* INIT's bytes past JT_PRE in the part's patch: a preset picked before the module was told (its code not yet in
     * SRAM) gets its own in the engine's copy (the part's patch keeps INIT's until it is picked again), and keeps them
     * through edits of it; otherwise the part's bytes as they are */
    if (any && jt_tail_fix(p->e.patch.b))
        p->told = 1;
    else if (!any || !p->told) {
        for (i = JT_PRE; i < MV_PATCH_BYTES; i++)
            p->e.patch.b[i] = src[i];
        p->told = 0;
    }
    jt_sanitize(p->e.patch.b);                   /* (an edit or a sent patch out of range: held in range) */
}

/* main loop: the part's patch was written. A preset picked: its own bytes past JT_PRE (see jt_tail_fix) */
static void jt_patch_changed(mod_part_v3 *t, uint8_t *patch, uint32_t how, uint32_t id)
{
    (void)t; (void)id;
    if (how == MOD3_PATCH_NEW && patch)
        (void)jt_tail_fix(patch);
}

static uint32_t jt_state(const mod_part_v3 *t)
{
    (void)t;
    return sizeof(jt_part_t);
}

static void jt_note_on(mod_part_v3 *t, mod_voice_v3 *v)
{
    jt_part_t *p = jt_of(t);
    uint32_t k = v->index;
    if (!p || k >= MOD3_NVOICE)
        return;
    jt_patch_in(t, p);                           /* (a preset picked just now: its sound from this note on) */
    if (p->vgate[k])                             /* the voice taken for another note: the old one ends */
        mv_engine_note_off(&p->e, p->vnote[k]);
    p->vnote[k] = v->note;
    p->vgate[k] = 1;
    mv_engine_note_on(&p->e, v->note, v->vel ? v->vel : 1u);
}

static void jt_legato(mod_part_v3 *t, mod_voice_v3 *v) { jt_note_on(t, v); }   /* (Melodee's LEGATO: a new key) */

/* the part's controls and patch, and the keys let go since the last block */
static void jt_block(mod_part_v3 *t)
{
    jt_part_t *p = jt_of(t);
    uint32_t k;
    if (!p)
        return;
    jt_patch_in(t, p);
    p->e.wheel = t->mw;                          /* (0..127) */
    p->e.bend14 = t->bend_raw;                   /* (-8192..8191: the MIDI scale; the patch sets the range) */
    for (k = 0; k < MOD3_NVOICE; k++) {
        const mod_voice_v3 *v = mod3_voice(t, k);
        if (p->vgate[k] && (!v->gate || !v->active)) {
            mv_engine_note_off(&p->e, p->vnote[k]);
            p->vgate[k] = 0;
        }
    }
}

/* 1: the voice's note has finished sounding (its key up and every JT voice of that note silent) */
static int jt_done(mod_part_v3 *t, mod_voice_v3 *v)
{
    jt_part_t *p = jt_of(t);
    uint32_t k = v->index, i;
    if (!p || k >= MOD3_NVOICE)
        return 1;
    if (p->vgate[k])
        return 0;
    for (i = 0; i < MV_NV; i++)
        if (p->e.v[i].note == p->vnote[k] && mv_env_active(&p->e.v[i].aenv))
            return 0;
    return 1;
}

static void jt_render(mod_part_v3 *t, mod_voice_v3 *v, int32_t *out, uint32_t n, const mod_vmod_v3 *m)
{
    (void)t; (void)v; (void)out; (void)n; (void)m;   /* (the part's sound comes from post) */
}

static uint32_t jt_cap(const mod_part_v3 *t)
{
    (void)t;
    return MV_NV;
}

static inline int32_t jt_gain(int32_t x) { return (int32_t)(((int64_t)x * JT_OUT_Q15) >> 15); }

/* the engine's block: the carry first, then whole MV_CTL blocks (the last one's rest carried on) */
static void jt_post(mod_part_v3 *t, int32_t *out, uint32_t n, uint32_t nr)
{
    jt_part_t *p = jt_of(t);
    int32_t *lp;
    uint32_t i, have, need;
    (void)nr;
    if (!p || n > MOD3_CTL)
        return;
    have = p->nq;
    for (i = 0; i < 2u * have; i++)
        jt_buf[i] = p->q[i];
    need = n > have ? (n - have + MV_CTL - 1u) / MV_CTL * MV_CTL : 0u;
    for (i = 2u * have; i < 2u * (have + need); i++)
        jt_buf[i] = 0;
    if (need)
        mv_engine_render(&p->e, jt_buf + 2u * have, need);   /* (adds Q15) */
    have += need;                                /* (>= n) */
    p->nq = have - n;
    for (i = 0; i < 2u * p->nq; i++)
        p->q[i] = jt_buf[2u * n + i];
    lp = mh->version >= 5u && mh->stereo ? mh->stereo(t) : 0;
    for (i = 0; i < n; i++) {
        int32_t l = jt_gain(jt_buf[2u * i]), r = jt_gain(jt_buf[2u * i + 1u]);
        if (lp) {
            lp[i] = l;
            out[i] += l + r;
        } else {
            out[i] += (l + r) >> 1;
        }
    }
}

static const mod_engine_v3 JT80X0 = {
    .name = "JT-80x0",
    .page_title = {"-", "-"},                    /* (no E1..E8 panel: jt_schema.h's pages) */
    .edit = {
        {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0},
        {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0},
        {"-", MOD3_F_INT, 0, 0, 0, 0, 0}, {"-", MOD3_F_INT, 0, 0, 0, 0, 0},
    },
    .npresets = (uint8_t)JT_NPRESETS,
    .knob = {MOD3_P_E0, MOD3_P_E0 + 1, MOD3_P_E0 + 2, MOD3_P_E0 + 3},   /* (the schema's HOME roles show instead) */
    .poly = MV_NV,
    .note_on = jt_note_on,
    .render = jt_render,
    .block = jt_block,
    .ownenv = 1,
    .done = jt_done,
    .legato = jt_legato,
    .post = jt_post,
    .cap = jt_cap,
    .state = jt_state,
    .patch_changed = jt_patch_changed,
    .pget = jt_pget,
    .pput = jt_pput,
    .caps = MOD3_CAP_WHEEL,                      /* (the engine plays the mod wheel: JP LFO2 MOD) */
};

MOD3_IDENT("bk40", "jt80x0", "JT80");
MOD3_EXPORT(mod_jt80x0) = {
    MOD3_SDK_HEAD,
    .engine = 0,
    .name = "JT-80x0",
    .npresets = (uint8_t)JT_NPRESETS,
    .eng = &JT80X0,
};
