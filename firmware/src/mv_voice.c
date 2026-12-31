/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance voice engine v0: implementation (signal flow, laws and limits in mv_voice.h). */
#include "mv_voice.h"
#include "mv_fixed.h"
#include "mv_pitch.h"

_Static_assert(MV_CTL == MV_LIM_N, "mv_lim works on the engine's control block");
#include "mv_tables.h"
#if MV_FLT_X && !MV_FLTX_APART
#include "mv_fltx.c"                            /* on a computer: float is native here (the FM-1: its own object) */
#endif

/* patch bytes (JP offsets) */
enum {
    B_LFO1_WAVE = 16, B_LFO1_RATE, B_LFO1_FADE, B_LFO2_RATE,
    B_RING = 21, B_XMOD, B_BALANCE, B_MOD_DEST, B_OSC_LFO1, B_PITCH_LFO2, B_PENV_DEPTH, B_PENV_A, B_PENV_D,
    B_OSC1_WAVE, B_OSC1_C1, B_OSC1_C2, B_OSC2_WAVE, B_OSC2_SYNC, B_OSC2_RANGE, B_OSC2_FINE, B_OSC2_C1, B_OSC2_C2,
    B_FLT_TYPE, B_FLT_SLOPE, B_CUTOFF, B_RESO, B_KEYFOLLOW, B_FLT_LFO1, B_FLT_LFO2, B_FENV_DEPTH,
    B_FENV_A, B_FENV_D, B_FENV_S, B_FENV_R, B_AMP_LEVEL, B_AMP_LFO1, B_AMP_LFO2,
    B_AENV_A, B_AENV_D, B_AENV_S, B_AENV_R, B_PAN_MODE,
    B_TONE_BASS = 59, B_TONE_TREBLE = 60, B_BEND_UP = 67, B_BEND_DOWN = 68, B_PORTA_SW, B_PORTA_TIME, B_MONO,
    B_LEGATO, B_OSC_SHIFT = 73, B_MORPH_BEND = 152, B_VELO_SW = 155, B_OCT_CTRL = 240, B_UNISON = 243, B_UNI_DET = 244,
    B_PATCH_GAIN = 245, B_OSC1_TABLE = 246, B_OSC2_TABLE = 247,
    B_WT_PHASE = 241, B_WT_RAND = 242,          /* WT's PHASE / RAND (Kris 11 Dec: JP bytes JT-80x0 never played) */
    B_OSC1_WARP = 236, B_OSC1_WAMT, B_OSC2_WARP, B_OSC2_WAMT   /* WT's WARP / AMOUNT (likewise) */
};

#define LOG2_CTL 4u                             /* MV_CTL = 16 frames */
#define MV_GATE_SHIFT 2                         /* SEQ GATE: a block moves the gain 1/4 of the way (~1.3 ms) */
enum { MODE_POLY, MODE_MONO, MODE_UNISON };     /* play modes (mv_ev_drain) */
/* X-MOD: 69 Hz of OSC1 deviation per knob step (JpXmodLaw, triangle calibration) as a Q32 step at MV_FS */
#ifndef XMOD_STEP_Q32                           /* (MV_RATE_RT: the rate in use's, mv_rate.h) */
#define XMOD_STEP_Q32 ((uint32_t)((69ull * 4294967296ull + MV_FS / 2u) / MV_FS))
#endif
#define XMOD_SAW_Q16   32768                    /* 0.50: saw family */
#define XMOD_P50_Q16   19399                    /* 0.296: pulse at 50 % */
#define XMOD_PSL_Q16   2147                     /* (0.296 - 0.277) / 0.58: per unit of |2 pw - 1| */
#define XMOD_SYNC_Q16  40829                    /* 0.623: under sync, non-pulse waves */
#if MV_FLT_X
/* cutoff codes (Q8) -> semitones (Q8), for FILTER TYPE 3 / 4 (mv_fltx.h): x 12 / codes-per-octave, Q16 */
#define CODE_TO_SEMI_Q16 ((int32_t)((12ll << 32) / MV_FLT_CODE_PER_OCT_Q16))
#endif
/* semitones (Q8) -> cutoff codes (Q8): x codes-per-octave / 12, in Q16 (a compile-time constant) */
#define SEMI_TO_CODE_Q16 (MV_FLT_CODE_PER_OCT_Q16 / 12)
/* key follow D2, codes (Q8) per (b - 64) x (note - 60): codes-per-octave x 256 / (12 x 32), or / (12 x 64) */
#define KEY_POS_Q16 ((int32_t)(((int64_t)MV_FLT_CODE_PER_OCT_Q16 * 256) / 384))
#define KEY_NEG_Q16 ((int32_t)(((int64_t)MV_FLT_CODE_PER_OCT_Q16 * 256) / 768))

#if MV_TRI_TABLE
#define W_JVTRI MV_W_JVTRI
#else
#define W_JVTRI MV_W_TRIMOD                     /* (no JvTRI table: TRI-MOD stands in for TRIANGLE; mv_build.h MV_TRI_TABLE) */
#endif
/* OSC1 byte 30: SUPER SAW, TRIANGLE MOD, NOISE, FEEDBACK, SQR, SAW, TRIANGLE, and JT-80x0's own (Kris 2 Dec): 7 SINE,
 * 8 WT (its bank: byte 246 OSC1 TABLE; Kris 4 Dec, one WT wave), 9 AJSAW (the Alpha Juno PWM saw, Kris 10 Dec; CTRL1 PW/PWM, CTRL2 PWM RATE: 11 Dec),
 * 10 HYPERSAW (the Virus TI's, Kris 11 Dec; CTRL1 SPREAD, CTRL2 DENSITY) -> the waves ported so far (SUPER SAW, FEEDBACK and
 * HYPERSAW have their own renderers, mv_ssaw / mv_jfbk / mv_hsaw; their entries here are unused) */
#if MV_WT
#define W_WT MV_W_WT
#else
#define W_WT MV_W_SAW                           /* (no tables built in, mv_build.h MV_WT: SAW stands in) */
#endif
#define OSC1_NW 11u
#define OSC2_NW 6u
static const uint8_t OSC1_W[OSC1_NW] = {MV_W_SAW, MV_W_TRIMOD, MV_W_SAW, MV_W_SAW, MV_W_SQR, MV_W_SAW, W_JVTRI, MV_W_SINE,
                                        W_WT, MV_W_AJSAW, MV_W_SAW};
/* which waves read CTRL2 as LFO1 -> CTRL1 depth (PWM, SHAPE, OFFSET): OSC1 TRI MOD / SQR / SAW / TRI, OSC2
 * SQR / SAW / TRI. The others: SUPER SAW MIX, NOISE RESO, FEEDBACK amount */
static const uint8_t OSC1_C2LFO[OSC1_NW] = {0, 1, 0, 0, 1, 1, 1, 0, 1, 0, 0};   /* (WT: CTRL2 = LFO1 -> SCAN. AJSAW: CTRL2 is
                                                   PWM RATE, its own LFO: see voice_block) */
static const uint8_t OSC2_C2LFO[OSC2_NW] = {1, 1, 1, 0, 0, 1};
/* OSC2 byte 33: SQR, SAW, TRIANGLE, NOISE, and JT-80x0's 4 SINE, 5 WT (its bank: byte 247 OSC2 TABLE) */
static const uint8_t OSC2_W[OSC2_NW] = {MV_W_SQR, MV_W_SAW, W_JVTRI, MV_W_SAW, MV_W_SINE, W_WT};
/* the wave bytes as table indices (a byte past the list, which the patch's clamp never lets through: SAW) */
#define W1_IX(v) ((v) < OSC1_NW ? (v) : 5u)
#define W2_IX(v) ((v) < OSC2_NW ? (v) : 1u)

/* a signed depth byte (64 = 0) through a JpModLaw table, with the depth knob scaled by g (Q30, the LFO1 fade:
 * the JT fades the depth CONTROL in, then applies the law), interpolated between bytes */
static int32_t depth_faded(const int16_t *t, uint32_t b, int32_t g)
{
    int32_t x = (64 << 8) + (int32_t)(((int64_t)((int32_t)b - 64) * 256 * g) >> 30);   /* byte, Q8 */
    int32_t i = x >> 8, fr = x & 255;
    if (i >= 127) return t[127];
    return t[i] + (((t[i + 1] - t[i]) * fr) >> 8);
}

/* x wheel / 127 (0..127), as x * wheel * 258 >> 15 (258 / 32768 = 1 / 127.0) */
static int32_t by_wheel(int32_t x, uint32_t w) { return (int32_t)(((int64_t)x * (int32_t)w * 258) >> 15); }

/* a tremolo's gain, Q15 (Kris 18 Dec 2026: it only dips): 1 - (a - m) / 2, a = |I| (0..1), m = I x LFO (-a..a).
 * 1 (32768) at the LFO's peak, 1 - a at its trough; held to 0..1 */
static int32_t trem_q15(int32_t a, int32_t m) { return mv_clamp(32768 - ((a - m) >> 1), 0, 32768); }

/* a part's patch bytes (UPPER: the patch, LOWER: lower) */
static const uint8_t *part_b(const mv_engine_t *e, uint32_t i) { return i ? e->lower.b : e->patch.b; }

/* ---- JP-8080 CONTROL and VELOCITY (Kris 22 Nov: claude/touch-velocity-pressure-proposal-2026-11-22.md, WP3).
 * The 40 morph-able parameters: the byte each moves, and where its CONTROL and VELOCITY offsets are (two 7-bit bytes,
 * 0..254, 127 = none; mv_params.h). OSC2 RANGE moves within 0..50 (offsets +-50), FINE within 0..100 (+-100), the
 * rest within 0..127. A parameter played = its byte + CONTROL x ctl / 127 + VELOCITY x vel / 127 (6b: velocity 0 no
 * offset, 127 all of it), rounded, held to its range. Only these bytes ever differ from the patch's */
typedef struct { uint8_t at, ctl, vel, hi; } mv_morph_t;
#define MV_NMORPH 40u
static const mv_morph_t MORPH[MV_NMORPH] = {
    {17, 74, 156, 127}, {18, 76, 158, 127}, {19, 78, 160, 127},                      /* LFO1 RATE, FADE; LFO2 RATE */
    {22, 80, 162, 127}, {23, 82, 164, 127},                                          /* X-MOD, BALANCE */
    {25, 84, 166, 127}, {26, 86, 168, 127},                                          /* PITCH LFO1, LFO2 */
    {27, 88, 170, 127}, {28, 90, 172, 127}, {29, 92, 174, 127},                      /* PITCH ENV DEPTH, A, D */
    {31, 94, 176, 127}, {32, 96, 178, 127},                                          /* OSC1 CTRL1, CTRL2 */
    {35, 98, 180, 50}, {36, 100, 182, 100}, {37, 102, 184, 127}, {38, 104, 186, 127},   /* OSC2 RANGE FINE CTRL1 2 */
    {41, 106, 188, 127}, {42, 108, 190, 127}, {43, 110, 192, 127},                   /* CUTOFF, RESO, KEY FOLLOW */
    {44, 112, 194, 127}, {45, 114, 196, 127}, {46, 116, 198, 127},                   /* FILTER LFO1, LFO2, ENV DEPTH */
    {47, 118, 200, 127}, {48, 120, 202, 127}, {49, 122, 204, 127}, {50, 124, 206, 127},   /* FILTER ENV A D S R */
    {51, 126, 208, 127}, {52, 128, 210, 127}, {53, 130, 212, 127},                   /* AMP LEVEL, LFO1, LFO2 */
    {54, 132, 214, 127}, {55, 134, 216, 127}, {56, 136, 218, 127}, {57, 138, 220, 127},   /* AMP ENV A D S R */
    {59, 140, 222, 127}, {60, 142, 224, 127},                                        /* TONE BASS, TREBLE */
    {62, 144, 226, 127}, {64, 146, 228, 127}, {65, 148, 230, 127}, {66, 150, 232, 127},   /* MULTI-FX LEVEL; DELAY */
    {70, 153, 234, 127},                                                             /* PORTA TIME */
};
/* offset x amount / 127 (amount 0..127, offset -127..+127), rounded half away from 0 */
static int32_t morph_by(int32_t off, uint32_t amount)
{
    const int32_t x = off * (int32_t)amount;
    return (x >= 0 ? x + 63 : x - 63) / 127;
}
/* the 40 bytes of dst from b's: b's byte + its CONTROL offset x ctl + (vel: its VELOCITY offset x vel). dst's other
 * bytes are not touched (the caller copied them from b) */
static void morph_set(uint8_t *dst, const uint8_t *b, uint32_t ctl, uint32_t vel)
{
    uint32_t i;
    for (i = 0; i < MV_NMORPH; i++) {
        const mv_morph_t *m = &MORPH[i];
        int32_t v = b[m->at];
        if (ctl) v += morph_by((int32_t)((uint32_t)b[m->ctl] << 7 | b[m->ctl + 1u]) - 127, ctl);
        if (vel) v += morph_by((int32_t)((uint32_t)b[m->vel] << 7 | b[m->vel + 1u]) - 127, vel);
        dst[m->at] = (uint8_t)mv_clamp(v, 0, m->hi);
    }
}
static void morph_copy(uint8_t *dst, const uint8_t *b)
{
    uint32_t i;
    for (i = 0; i < MV_PATCH_BYTES; i++) dst[i] = b[i];
}
/* the views (RAM in .pool: 1.5 KB, the 96 KB is full): a part's bytes as it plays them (CONTROL, and VELOCITY at the
 * part's last note: what the part reads once for its voices), and each core's copy for a voice's own velocity */
static uint8_t mv_pview[2][MV_PATCH_BYTES] MV_POOL;
static uint8_t mv_vview[2][2][MV_PATCH_BYTES] MV_POOL;   /* [core][part] */

void mv_engine_init(mv_engine_t *e)
{
    uint32_t v;
#if MV_FLT_X
    mv_fltx_init();                             /* FILTER TYPE 3 / 4: the SH-101's tables (float, once) */
#endif
    mv_patch_init(&e->patch);
    mv_patch_init(&e->lower);
    for (v = 0; v < MV_PF_N; v++) e->perf[v] = MV_PERF_DEF[v];
#if !MV_MELODEE
    mv_fx_init(&e->fx);
    mv_rv_init(&e->rv);
    mv_lim_init(&e->fxlim);
    mv_lim_init(&e->lim);
#else
    mv_fx_init(&e->fx);                         /* (the module sets the FX's lines after this: mv_fx_t.ml, .dl) */
    e->fxlim.pending = 0;                       /* (the module's tail flag: see the render) */
#endif
    for (v = 0; v < MV_RV_N; v++) e->rvb[v] = 0;   /* reverb off until the settings load (mvance.c) */
#if !MV_MELODEE                                 /* (the module: no arp or sequencer; Melodee has its own) */
    mv_arp_init(&e->arp);
#endif
    for (v = 0; v < MV_ARP_N; v++) e->arpb[v] = MV_ARP_DEF[v];   /* arp off (its defaults) until the settings load */
    e->outg = MV_OUTG_0DB;                      /* OUT GAIN: 0 dB until the settings load (Melodee: always) */
    e->arpsync = 0;                             /* ARP SYNC KEY until the settings load */
    e->tempo = 120; e->arp_beat = 22050u; e->arp_start = 0; e->arp_live = 0; e->seq_at = 0;
#if !MV_MELODEE
    mv_seq_init(&e->seq);                       /* the sequencer: empty and stopped, its defaults until the settings */
#endif
    for (v = 0; v < MV_SQ_N; v++) e->seqb[v] = MV_SQ_DEF[v];
    for (v = 0; v < MV_CK_N; v++) e->ckb[v] = MV_CK_DEF[v];   /* the metronome: OFF until the settings load */
    mv_click_init(&e->click, MV_FS); e->ck_acc = 0; e->ck_pre = 0;
    e->seq_run = 0; e->seq_restart = 0; e->seq_arm = 0; e->seq_clear[0] = e->seq_clear[1] = 0;
    e->seq_ext = 0; e->seq_pulse = 0; e->seq_live = 0; e->seq_armed = 0;
    e->seq_ln = 0; e->seq_lroot = MV_SEQ_NOROOT; e->seq_load = 0; e->seq_lrom = 0; e->seq_lbytes = 0;
    e->seq_lkind = MV_SEQL_CLIP; e->seq_both = 0; e->seq_lwrap = 0; e->seq_llen = 0; e->seq_bnext = 0;
    e->seq_ldrop = 0; e->seq_lhold = 0;
    for (v = 0; v < 16u; v++) e->seq_xkey[0][v] = e->seq_xkey[1][v] = 0;
    e->lfo1_sync_inc[0] = e->lfo1_sync_inc[1] = 0;   /* free until the main loop says (mv_engine_sync) */
    e->sync_s[0] = e->sync_s[1] = 0;            /* OFF, matching lfo1_sync_inc 0 */
    e->sync_beat[0] = e->sync_beat[1] = 0;
    e->fx_minc = 0; e->fx_dtap = 0;             /* the FX free until the main loop says (mv_engine_sync) */
    e->fx_ds = e->fx_cs = 0; e->fx_beat = 0;
    for (v = 0; v < MV_NV; v++) {
        mv_voice_t *p = &e->v[v];
        p->o1.ph = 0; p->o1.inc = 0; p->o2.ph = 0; p->o2.inc = 0;
        mv_env_kill(&p->aenv); mv_env_kill(&p->fenv); mv_env_kill(&p->penv);
        mv_flt_reset(&p->flt);
        p->flt_key[0] = p->flt_key[1] = p->flt_key[2] = 0xFF;   /* forces the first mv_flt_set */
#if MV_FLT_X
        mv_fltx_reset(&p->fx, 0x6C8E9CF5u * (v + 1u));   /* (each voice its own circuit noise) */
#endif
        p->gain = 0; p->age = 0; p->note = 0; p->gate = 0; p->clk = 0; p->sync_live = 0;
        p->g_cur = p->g_tgt = 0; p->g_on = 0; p->det_q8 = 0; p->part = MV_PART_UP;
        p->ss.hx = p->ss.hy = 0;
        p->ss.key_ok = 0;
        mv_ssaw_set(&p->ss, 0, 0, 0);
        p->ss.rng = 0x9E3779B9u * (v + 1u);     /* each voice its own phase sequence */
        mv_jfbk_init(&p->fb, e->jf_line[v]);
        mv_hsaw_init(&p->hs, 0x7F4A7C15u * (v + 1u));   /* HYPERSAW: each voice its own phase sequence */
        mv_flt_reset(&p->nf[0]); mv_flt_reset(&p->nf[1]);
        p->nkey[0][0] = p->nkey[1][0] = 0xFF;   /* forces the first mv_flt_lp */
        p->nrng = 0x2F6E2B1u + v * 65537u;      /* (decimal: the build reads hex 0x1xxxx as a register address) */
    }
    for (v = 0; v < 2u; v++) {                  /* the parts: UPPER keeps the seeds the single engine had (its renders
                                                   stay bit-identical); LOWER's differ, so two S&H LFOs never lock (JT) */
        mv_part_t *P = &e->part[v];
        mv_lfo_init(&P->lfo1, v ? 0x2468ACEu : 0x1234567u);
        mv_lfo_init(&P->lfo2, v ? 0x13579BDu : 0x7654321u);
        mv_lfo_init(&P->pwm, 0x2F1C3A5u); P->pwm_u = 0;
        P->nstack = 0; P->uni_note = -1; P->mode = MODE_POLY; P->last_inc = 0; P->bal_g = 32768;
        P->gate_t = 127u; P->gate_g = 32768;   /* SEQ GATE: open */
        P->gramp.used = 0; P->gramp_trk = (uint8_t)v;
        P->pc_n = P->cc_n = 0; P->pc_used = 0; P->ch_id = 0; P->ch_t = 0; P->g_from = 0;   /* GLIDE CHORD: none yet */
        P->v0 = 0; P->nvp = v ? 0u : MV_NV;
    }
    e->slice_key = MV_KEY_SINGLE | (uint32_t)MV_NV << 8 | (uint32_t)MV_NV << 16;   /* SINGLE on all MV_NV: matches the
                                                   parts above (one core: the first slice cuts it to 8) */
    e->au_in_w = e->au_in_r = e->au_out_w = e->au_out_r = 0;
#if !MV_MELODEE
    e->all_off = 0;
#endif
    for (v = 0; v < 16u; v++) e->au_take[0][v] = e->au_take[1][v] = 0;
    e->au_take_w[0] = e->au_take_w[1] = 0;
    e->bend14 = 0; e->wheel = 0; e->ev_w = e->ev_r = 0; e->ages = 0; e->smp = 0; e->tone_b = e->tone_t = 0; e->ctl_s = 0; e->tone_ready = 0;
    e->nv = MV_NV;                              /* all of them (one core: 8 at use, mv_nv_avail). 8 Super Saw voices
                                                   peaked at 76 % on one core; the FM-1 has 12 on two (Kris 2 Dec) */
}

static void mv_ev_push(mv_engine_t *e, uint32_t ev)
{
    uint32_t w = e->ev_w;
    if (w - e->ev_r >= MV_EVQ) return;          /* full: drop (32 notes inside one 5.8 ms buffer) */
    e->evq[w & (MV_EVQ - 1u)] = ev;
    e->ev_w = w + 1u;                           /* published after the slot is written */
}
void mv_engine_note_on(mv_engine_t *e, uint32_t note, uint32_t vel)
{
    if (note < 128u && vel) mv_ev_push(e, MV_TO_ROUTE << 16 | 1u << 15 | note << 7 | (vel & 127u));
}
void mv_engine_note_off(mv_engine_t *e, uint32_t note) { if (note < 128u) mv_ev_push(e, MV_TO_ROUTE << 16 | note << 7); }
void mv_engine_note_to(mv_engine_t *e, uint32_t note, uint32_t vel, uint32_t to)
{
    if (note < 128u && (to & 3u)) mv_ev_push(e, (to & 3u) << 16 | (vel ? 1u << 15 | (vel & 127u) : 0u) | note << 7);
}
void mv_engine_note_direct(mv_engine_t *e, uint32_t note, uint32_t vel, uint32_t to)
{
    if (note < 128u && (to & 3u))
        mv_ev_push(e, 1u << 18 | (to & 3u) << 16 | (vel ? 1u << 15 | (vel & 127u) : 0u) | note << 7);
}

/* ---- play modes (JT VoiceAllocator, the JP bytes 69..72, 243, 244), per part ---- */
#ifndef GLIDE_SNAP                              /* (MV_RATE_RT: the rate in use's, mv_rate.h) */
#define GLIDE_SNAP 9739u                        /* 0.1 Hz as a Q32 step at MV_FS: the JT's snap distance */
#endif

static uint32_t note_inc(uint32_t note) { return mv_pitch_inc((int32_t)note * 256); }   /* the note alone */

/* the glide's start for a voice moving to note (JT Voice: seeded from the part's last note, so a stolen or idle
 * voice slides from what was last played; an in-flight glide carries on from where it is). GLIDE CHORD sets
 * P->g_from first: the slide starts there instead */
static void glide_to(mv_part_t *P, const uint8_t *b, mv_voice_t *p, uint32_t note)
{
    uint32_t tgt = note_inc(note);
    if (b[B_PORTA_SW] && P->g_from) {
        p->g_cur = P->g_from;
        p->g_tgt = tgt;
        p->g_on = 1;
    } else if (b[B_PORTA_SW] && P->last_inc) {
        if (!p->g_on) p->g_cur = P->last_inc;
        p->g_tgt = tgt;
        p->g_on = 1;
    } else {
        p->g_cur = p->g_tgt = tgt;
        p->g_on = 0;
    }
    P->last_inc = tgt;
}

/* a full strike: envelopes from their current level, random start phases, the glide seeded; vel 1..127 */
static void strike(mv_engine_t *e, mv_part_t *P, const uint8_t *b, mv_voice_t *p, uint32_t note, uint32_t vel)
{
    const int fresh = !mv_env_active(&p->aenv);   /* from silence (else a steal, a retrigger, MONO's next note) */
    if (fresh) mv_flt_reset(&p->flt);           /* a silent voice starts clean */
#if MV_FLT_X
    if (fresh) mv_fltx_reset(&p->fx, 0x6C8E9CF5u * (uint32_t)(p - e->v + 1));
#endif
    glide_to(P, b, p, note);
    p->note = (uint8_t)note; p->gate = 1; p->age = ++e->ages;
    p->vel = (uint8_t)vel;
    p->eat_off = 0; p->chord = P->ch_id;
    /* the envelopes start from their current level (a steal or retrigger never jumps) */
    mv_env_set(&p->aenv, b[B_AENV_A], b[B_AENV_D], b[B_AENV_S], b[B_AENV_R]);
    mv_env_set(&p->fenv, b[B_FENV_A], b[B_FENV_D], b[B_FENV_S], b[B_FENV_R]);
    mv_env_set(&p->penv, b[B_PENV_A], b[B_PENV_D], 0, b[B_PENV_D]);
    mv_env_on(&p->aenv); mv_env_on(&p->fenv); mv_env_on(&p->penv);
    mv_lfo_key(&P->lfo1);                       /* the LFO1 fade restarts on any key of the part (JT: per layer) */
    if (fresh) {
        /* random start phases (as the JT's OscSection::noteOn), FROM SILENCE ONLY (Kris 2 Nov, S2: fm1-port/mvance-
         * crackle-diagnosis-2026-11-02.md). On a voice still sounding, new phases are a waveform jump, a click at
         * its level (216 of 224 strikes in dense playing; every MONO note): there the oscillators, the Super Saw's
         * seven, the feedback osc and the sync clock run on and the new pitch takes over from where they are (the
         * lockstep the JT's random phases prevent only happens from silence). The JT takes 10 bits each; here the
         * hash's full 32 bits (finer, the same job): keeping 10 bits at the top made the compiler emit the mask
         * 0xFFC00000, which the build's ROM check rightly refuses (it is a chip-ROM address) */
        uint32_t seed = e->ages * 2654435761u, ph0 = seed, ph1 = seed * 2246822519u;
        p->o1.ph = ph0; p->o2.ph = ph1;
        p->sync_live = 0;                       /* the sync clock re-seeds from OSC1 */
        mv_ssaw_key(&p->ss);                    /* SUPER SAW: seven new random phases (Szabo 3.4) */
        mv_jfbk_key(&p->fb, ph0);               /* FEEDBACK: every note fresh, from OSC1's phase */
        mv_hsaw_key(&p->hs);                    /* HYPERSAW: nine new random phases (the TI never resets them) */
    }
    if (b[B_WT_PHASE] != 0u) {                  /* WT's PHASE (Kris 11 Dec 2026, warp stage 1; Serum's PHASE / RAND): a WT
                                                   oscillator starts EVERY note (a steal, MONO's next) at PHASE, 3 degrees a
                                                   step, plus up to RAND / 128 of a cycle at random, each oscillator its own.
                                                   FREE (0): as above. Legato does not strike, so it runs on, as Serum's */
        const uint32_t ph = (uint32_t)(b[B_WT_PHASE] - 1u) * 35791394u;   /* x 2^32 / 120 (to 2e-8 of a cycle) */
        const uint32_t rnd = b[B_WT_RAND];
        uint32_t h = (e->ages + 0x7F4A7C15u) * 2654435761u, r1, r2;
        h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
        r1 = h; r2 = (h * 3266489917u) ^ (h >> 16);
        if (b[B_OSC1_WAVE] == MV_OSC1_WT) p->o1.ph = ph + (rnd >= 127u ? r1 : (r1 >> 7) * rnd);
        if (b[B_OSC2_WAVE] == MV_OSC2_WT) p->o2.ph = ph + (rnd >= 127u ? r2 : (r2 >> 7) * rnd);
    }
}

/* LEGATO: the pitch moves (gliding if PORTAMENTO is on), envelopes and phases carry on. Refused (0) when the
 * voice is not held (releasing or idle): the caller strikes instead (JT Voice::legatoTo) */
static int legato(mv_engine_t *e, mv_part_t *P, const uint8_t *b, mv_voice_t *p, uint32_t note)
{
    if (!p->gate || !mv_env_active(&p->aenv)) return 0;
    glide_to(P, b, p, note);
    p->note = (uint8_t)note;
    p->age = ++e->ages;
    return 1;
}

static void release(mv_voice_t *p)
{
    p->gate = 0;
    mv_env_off(&p->aenv); mv_env_off(&p->fenv); mv_env_off(&p->penv);
}

/* the mono note stack: last-note priority, a release returns to the newest key still held */
static void stack_remove(mv_part_t *P, uint32_t note)
{
    uint32_t i, j;
    for (i = 0; i < P->nstack; i++)
        if (P->stack[i] == note) {
            for (j = i; j + 1u < P->nstack; j++) P->stack[j] = P->stack[j + 1u];
            P->nstack--;
            return;
        }
}
static void stack_push(mv_part_t *P, uint32_t note)
{
    stack_remove(P, note);
    if (P->nstack < sizeof P->stack) P->stack[P->nstack++] = (uint8_t)note;
}

/* UNISON detune across the part's voices: -spread/2 .. +spread/2, evenly; spread = DETUNE / 50 of a semitone at
 * most (JT applyUnisonDetune, kUnisonMaxSpreadSemis 1); both oscillators. 0 outside UNISON */
static void unison_spread(mv_engine_t *e, const mv_part_t *P, const uint8_t *b, uint32_t on)
{
    uint32_t v, n = P->nvp, det = b[B_UNI_DET] > 50u ? 50u : b[B_UNI_DET];
    int32_t spread = (int32_t)(det * 256u / 50u);   /* Q8 semitones */
    for (v = 0; v < n; v++)
        e->v[P->v0 + v].det_q8 = (int16_t)(on && n > 1u ? -spread / 2 + spread * (int32_t)v / (int32_t)(n - 1u) : 0);
}

/* the cut of the voices between the parts (ISR, a block's start): SINGLE gives UPPER the first nv, DUAL / SPLIT
 * LOWER the first VOICES and UPPER the rest (the JT's voice split, 1+7 .. 7+1 of 8, scaled: mv_vsplit_lo). Only
 * when it moves: every voice fades out in one block (no voice keeps the other part's note) and the parts' note
 * state clears. All of it within mv_nv_avail(): 8 on one core, so a CPU1 retiring cuts the voices back */
static void slice(mv_engine_t *e)
{
    uint32_t mode = e->perf[MV_PF_MODE] > MV_KEY_SPLIT ? MV_KEY_SINGLE : e->perf[MV_PF_MODE];
    const uint32_t tot = mv_nv_avail(), vs = e->perf[MV_PF_VSPLIT] % 7u;
    uint32_t nv = e->nv < 1u ? 1u : e->nv > tot ? tot : e->nv, lo, v, i;
    uint32_t key = mode | (mode ? vs : 0u) << 4 | (mode ? 0u : nv) << 8 | tot << 16;
    if (key == e->slice_key) return;
    if ((e->slice_key & 15u) != mode || mode || e->slice_key >> 16 != tot)   /* (nv alone moving in SINGLE: the
                                                   voices above it finish, as before; the cap moving: all fade) */
        for (v = 0; v < MV_NV; v++) { e->v[v].gate = 0; mv_env_fade(&e->v[v].aenv); }
    e->slice_key = key;
    lo = mode ? mv_vsplit_lo(vs, tot) : 0u;     /* LOWER's share: 1..tot-1 */
    e->part[MV_PART_LO].v0 = 0; e->part[MV_PART_LO].nvp = (uint8_t)lo;
    e->part[MV_PART_UP].v0 = (uint8_t)lo; e->part[MV_PART_UP].nvp = (uint8_t)(mode ? tot - lo : nv);
    for (v = 0; v < MV_NV; v++) e->v[v].part = (uint8_t)(v < lo ? MV_PART_LO : MV_PART_UP);
    for (i = 0; i < 2u; i++) { e->part[i].nstack = 0; e->part[i].uni_note = -1; }
}

/* ---- GLIDE MODE CHORD (Kris 14 Dec 2026: jt80x0-poly-glide-seq-edit-proposal-2026-12-14.md, 3a; POLY with
 * PORTAMENTO on) ----
 * Note-ons within MV_CHORD_MS of a chord's first make one chord. Each takes the nearest note of the chord before
 * that no note of this chord has taken yet (a tie: the lower), so the voices lead to the nearest notes without
 * waiting for the whole chord (nothing is delayed). If a voice still holds that note (the chords overlap, as on a
 * TB-303) it moves there without a new attack, gliding from where it is; otherwise the note strikes a voice as
 * POLY does, gliding from that note. A chord with more notes than the last: the extra ones glide from its nearest
 * note, taken or not. No chord before: from the part's last note, as LAST */
#define MV_CHORD_MS 50u                         /* (decision 3a) */

static int chord_on(const mv_engine_t *e, const uint8_t *b, uint32_t pi)
{
    return e->perf[MV_PF_GLIDE(pi)] == MV_GLIDE_CHORD && b[B_PORTA_SW];
}

/* a note-on: a new chord when the last one began MV_CHORD_MS ago or more (the old one is then the one to lead from) */
static void chord_mark(const mv_engine_t *e, mv_part_t *P)
{
    if (P->cc_n && e->smp - P->ch_t < (uint32_t)MV_FS / (1000u / MV_CHORD_MS)) return;
    if (P->cc_n) {                              /* (an empty chord: the previous one stays the one to lead from) */
        uint32_t i;
        for (i = 0; i < P->cc_n; i++) P->pc[i] = P->cc[i];
        P->pc_n = P->cc_n;
    }
    P->cc_n = 0; P->pc_used = 0; P->ch_id++; P->ch_t = e->smp;
}

/* the previous chord's note nearest note: its index, taken first when free (free: 1 if it was), -1 none */
static int32_t chord_near(const mv_part_t *P, uint32_t note, int *free_)
{
    int32_t best = -1, bestf = -1;
    uint32_t d, db = 0xFFFFu, dbf = 0xFFFFu, i;
    for (i = 0; i < P->pc_n; i++) {
        d = note > P->pc[i] ? note - P->pc[i] : P->pc[i] - note;
        d = d * 2u + (P->pc[i] > note);         /* (a tie: the lower) */
        if (d < db) { db = d; best = (int32_t)i; }
        if (!(P->pc_used >> i & 1u) && d < dbf) { dbf = d; bestf = (int32_t)i; }
    }
    *free_ = bestf >= 0;
    return bestf >= 0 ? bestf : best;
}

/* a note event into one part's voices, by its play mode: vel 1..127 on, 0 off. From the key queue, the arp, the
 * sequencer */
static void ev_play(mv_engine_t *e, uint32_t pi, uint32_t note, uint32_t vel)
{
    mv_part_t *P = &e->part[pi];
    const uint8_t *b = part_b(e, pi);
    const uint32_t on = vel != 0u;
    uint32_t v, n = P->nvp, v0 = P->v0;
    if (on) P->vel_last = (uint8_t)vel;         /* (the part's last note: JP VELOCITY on its LFOs and the FX) */
    /* FEEDBACK OSC (OSC1 wave 3) plays one voice, last-note priority, as the JP does (JE-8086, 8 Dec 2026: a held
     * four-note chord with FEEDBACK sounds only its last note; with SAW all four). It also keeps the 88.2 kHz loop's
     * cost to one voice. MONO's own LEGATO byte still applies */
    uint32_t mode = b[B_OSC1_WAVE] == 3u ? MODE_MONO : b[B_UNISON] ? MODE_UNISON : b[B_MONO] ? MODE_MONO : MODE_POLY;
    if (!n) return;                             /* a part without voices (LOWER in SINGLE) */
    if (mode != P->mode) {                      /* a mode change: the part's voices out (a one-block fade, no click)
                                                   and its stack cleared, so nothing is left stuck (as the JT) */
        for (v = 0; v < n; v++) { e->v[v0 + v].gate = 0; mv_env_fade(&e->v[v0 + v].aenv); }
        P->nstack = 0; P->uni_note = -1;
        P->mode = (uint8_t)mode;
        unison_spread(e, P, b, mode == MODE_UNISON);
    }
    if (mode == MODE_MONO) {                    /* one voice (the slice's first), last-note priority */
        mv_voice_t *p = &e->v[v0];
        if (on) {
            uint32_t held = P->nstack != 0u;
            stack_push(P, note);
            if (!(b[B_LEGATO] && held && legato(e, P, b, p, note))) strike(e, P, b, p, note, vel);
        } else {
            /* only the sounding key (the newest held) moves the voice: releasing an older, silent key just
               leaves the stack (it used to re-strike the sounding note, Kris 2 Nov) */
            const uint32_t was_top = P->nstack != 0u && P->stack[P->nstack - 1u] == note;
            stack_remove(P, note);
            if (!was_top) {
                /* nothing to do: the voice keeps playing the newest key */
            } else if (P->nstack) {             /* back to the newest key still held: legato moves the pitch,
                                                   else a retrigger (the JT's v1 decision, kept) */
                uint32_t ret = P->stack[P->nstack - 1u];
                if (!(b[B_LEGATO] && legato(e, P, b, p, ret))) strike(e, P, b, p, ret, p->vel);   /* (the key
                                                   held again: the velocity it is sounding with) */
            } else if (p->gate) {
                release(p);
            }
        }
        return;
    }
    if (mode == MODE_UNISON) {                  /* every voice of the part on the one held note (the JT's unison) */
        if (on) {
            if (b[B_LEGATO] && P->uni_note >= 0 && P->uni_note != (int32_t)note && legato(e, P, b, &e->v[v0], note)) {
                for (v = 1; v < n; v++) legato(e, P, b, &e->v[v0 + v], note);
            } else {
                for (v = 0; v < n; v++) strike(e, P, b, &e->v[v0 + v], note, vel);
            }
            P->uni_note = (int32_t)note;
            unison_spread(e, P, b, 1);          /* (the voice count may have changed) */
        } else if ((int32_t)note == P->uni_note) {
            for (v = 0; v < n; v++) if (e->v[v0 + v].gate) release(&e->v[v0 + v]);
            P->uni_note = -1;
        }
        return;
    }
    if (!on) {                                  /* POLY key up: every voice of the part on this note */
        for (v = 0; v < n; v++) {
            mv_voice_t *p = &e->v[v0 + v];
            if (!p->gate || p->note != note) continue;
            if (p->eat_off) { p->eat_off = 0; continue; }   /* (GLIDE CHORD: the old key of a note slid onto itself) */
            release(p);
        }
        return;
    }
    if (chord_on(e, b, pi)) {                   /* GLIDE CHORD (above) */
        int free_;
        int32_t k;
        chord_mark(e, P);
        k = chord_near(P, note, &free_);
        if (P->cc_n < MV_NV) P->cc[P->cc_n++] = (uint8_t)note;
        if (k >= 0) {
            const uint32_t pn = P->pc[k];
            if (free_) {
                P->pc_used |= 1u << k;
                for (v = 0; v < n; v++) {       /* overlapped: the voice still holding it moves (no new attack) */
                    mv_voice_t *p = &e->v[v0 + v];
                    if (p->gate && p->note == pn && p->chord != P->ch_id && mv_env_active(&p->aenv)) {
                        P->g_from = p->g_cur;   /* (from where it is: a slide in flight carries on) */
                        glide_to(P, b, p, note);
                        P->g_from = 0;
                        p->eat_off = pn == note;
                        p->note = (uint8_t)note; p->age = ++e->ages; p->chord = P->ch_id;
                        return;
                    }
                }
            }
            P->g_from = note_inc(pn);           /* else a strike below, gliding from that note */
        }
    }
    {   /* POLY: the same note, else a free voice, else the quietest release, else the oldest held: within the
         * part's voices (SINGLE: the first nv, the main loop's voice limit) */
        uint32_t pick = 0, best = 0xFFFFFFFFu;
        for (v = 0; v < n; v++) {
            const mv_voice_t *p = &e->v[v0 + v];
            uint32_t score = p->gate && p->note == note ? 0u
                           : !mv_env_active(&p->aenv) ? 1u
                           : p->gate ? 0x80000000u + (p->age & 0x7FFFFFFFu) : 2u + ((uint32_t)p->aenv.level >> 2);
            if (score < best) { best = score; pick = v; }
        }
        strike(e, P, b, &e->v[v0 + pick], note, vel);
        P->g_from = 0;
    }
}

/* where a key goes (the JT's PerfRouter: the channel gate first, the mask, then the mode / split): MV_TO_* bits */
static uint32_t route(const mv_engine_t *e, uint32_t note, uint32_t to)
{
    uint32_t mode = e->perf[MV_PF_MODE];
    if (mode == MV_KEY_DUAL) return to;
    if (mode == MV_KEY_SPLIT) return to & (note < e->perf[MV_PF_SPLIT] ? MV_TO_LO : MV_TO_UP);
    return to & MV_TO_UP;                       /* SINGLE: UPPER alone */
}

/* the parts the arp plays (MV_TO_* bits): ARP AUTO follows the mode (SINGLE UPPER, DUAL both, SPLIT LOWER) */
static uint32_t arp_parts(const mv_engine_t *e)
{
    uint32_t mode = e->perf[MV_PF_MODE], a = e->perf[MV_PF_ARP];
    if (mode == MV_KEY_SINGLE) return MV_TO_UP;
    if (a == MV_ARPP_UPPER) return MV_TO_UP;
    if (a == MV_ARPP_LOWER) return MV_TO_LO;
    if (a == MV_ARPP_BOTH) return MV_TO_UP | MV_TO_LO;
    return mode == MV_KEY_SPLIT ? MV_TO_LO : MV_TO_UP | MV_TO_LO;
}

/* the key queue: a key for an arp part goes to the arp (it consumes the keys: Skiff's model), the rest to the
 * parts' voices. A key UP goes to every part it may have reached (a split moved meanwhile leaves nothing stuck) */
static void mv_ev_drain(mv_engine_t *e)
{
    while (e->ev_r != e->ev_w) {
        uint32_t ev = e->evq[e->ev_r & (MV_EVQ - 1u)], note = ev >> 7 & 127u, on = ev >> 15 & 1u, to = ev >> 16 & 3u;
        uint32_t direct = ev >> 18 & 1u;       /* (the FM-1's keys: their parts already chosen) */
        uint32_t t = on ? (direct ? to : route(e, note, to)) : to, ap = e->arp_live ? arp_parts(e) : 0u, i;
        e->ev_r++;
#if !MV_MELODEE                                 /* (the module: arp_live and seq_live are never set) */
        if (on && e->seq_live) {                /* SEQ TRANSPOSE (phase 2, 5a: transpose > arp > voices): a key for a
                                                   part whose track transposes sets its offset, and goes nowhere else.
                                                   Not while that track is armed: REC records and plays its keys (Kris
                                                   7 Nov, 1a: TRANSPOSE took every key after the first one recorded).
                                                   The key is marked taken for that part, for its key-up below */
            for (i = 0; i < 2u; i++)
                if ((t >> i & 1u) && !(e->seq_armed >> i & 1u) && mv_seq_xpose_on(&e->seq, e->seqb, i)) {
                    mv_seq_transpose(&e->seq, i, note);
                    e->seq_xkey[i][note >> 3] |= (uint8_t)(1u << (note & 7u));
                    t &= ~(1u << i);
                }
            if (!t) continue;
        }
        if (!on)                                /* a key-up: not to a part whose TRANSPOSE took its key-down (it would
                                                   end the line's note at that pitch: Kris 21 Dec, a fast jump skipped
                                                   a note). Every other key-up still goes everywhere, so a key held
                                                   from before (PLAY, TRANSPOSE on, a split move) still ends */
            for (i = 0; i < 2u; i++)
                if (e->seq_xkey[i][note >> 3] >> (note & 7u) & 1u) {
                    e->seq_xkey[i][note >> 3] &= (uint8_t)~(1u << (note & 7u));
                    t &= ~(1u << i);
                }
        if (t & ap) mv_arp_key(&e->arp, e->arpb, note, (int)on);
        if (e->seq_live && (t & e->seq_armed))  /* SEQ: an armed track writes the key (it still plays below) */
            for (i = 0; i < 2u; i++)
                if (t >> i & e->seq_armed >> i & 1u) mv_seq_key(&e->seq, e->seqb, i, note, on ? (ev & 127u) : 0u);
#endif
        for (i = 0; i < 2u; i++)
            if (t >> i & 1u & ~(ap >> i)) ev_play(e, i, note, on ? ((ev & 127u) ? ev & 127u : 1u) : 0u);
    }
}

/* the arp, a block at a time (before the voices render it): its switch, MIDI START, then its notes into ev_play
 * on its part(s). grid: SYNC BEAT, called after seq_block: while the sequencer runs, on the tick it has just played */
static void arp_block(mv_engine_t *e, uint32_t n, uint32_t grid)
{
    uint16_t ev[MV_ARP_EVMAX];
    uint32_t k, ne = 0, on = e->arpb[MV_ARP_ON] != 0u, v, i, ap = arp_parts(e);
    if (on != e->arp_live) {
        if (on) {                               /* ON: its parts' key voices out (they fade), the arp starts empty */
            for (v = 0; v < MV_NV; v++)
                if (e->v[v].gate && (ap >> e->v[v].part & 1u)) { e->v[v].gate = 0; mv_env_fade(&e->v[v].aenv); }
            for (i = 0; i < 2u; i++) if (ap >> i & 1u) { e->part[i].nstack = 0; e->part[i].uni_note = -1; }
            mv_arp_init(&e->arp);
        } else {
            ne = mv_arp_stop(&e->arp, ev);      /* OFF: its notes end; keys play the voices again */
        }
        e->arp_live = (uint8_t)on;
    }
    if (e->arp_start) { e->arp_start = 0; mv_arp_restart(&e->arp); }
    if (on) {
        const uint32_t beat = e->arp_beat ? e->arp_beat : 22050u;
        if (grid && e->seq_live) ne = mv_arp_grid(&e->arp, e->arpb, n, beat, e->seq.first ? ~0u : e->seq.ticks - 1u, ev);
        else ne = mv_arp_tick(&e->arp, e->arpb, n, beat, ev);
    }
    for (k = 0; k < ne; k++)
        for (i = 0; i < 2u; i++)
            if (on ? ap >> i & 1u : 1u)       /* (OFF's note-offs: to both) */
                ev_play(e, i, ev[k] >> 7 & 127u, ev[k] >> 15 ? ((ev[k] & 127u) ? ev[k] & 127u : 1u) : 0u);
}

/* the sequencer's notes into a part (mv_seq's callback): straight to its voices, not through the arp (5a). An
 * automation point (MV_SEQ_PT) goes to the main loop instead (au_out: it applies the CC) */
/* a SEQ GATE point of track trk played into part p: its level now; a shaped one (mv_ramp.h SHAPE: its tick offset in
 * the grid step) opens a ramp to the track's next gate point, run a block at a time (gate_ramp_run). Kris 21 Dec */
static void gate_point(mv_engine_t *e, uint32_t p, uint32_t trk, uint32_t val)
{
    mv_part_t *P = &e->part[p];
    const mv_seq_track_t *T = &e->seq.t[trk];
    uint32_t tick = T->tick, shape = MV_RAMP_SHAPE(tick), t1, v1;
    P->gate_t = (uint8_t)val;
    P->gramp.used = 0;
    if (shape == MV_RAMP_STEP) return;
    P->gramp.shape = (uint8_t)shape; P->gramp.cc = (uint8_t)MV_SEQ_GATE_CC;
    P->gramp.v0 = P->gramp.v1 = P->gramp.last = (uint8_t)val;
    P->gramp.tick = (uint16_t)tick; P->gramp.t0 = (uint16_t)(tick - shape); P->gramp.dur = 0;
    P->gramp_trk = (uint8_t)trk;
    if (mv_ramp_find(T->ev, T->n, T->rom, T->rom_bytes, T->len, tick, MV_SEQ_GATE_CC, &t1, &v1)) {
        P->gramp.used = 1;                      /* (mv_ramp_end drops it again when it ramps nowhere) */
        mv_ramp_end(&P->gramp, t1, v1, T->len);
    }
}

#if !MV_MELODEE
/* each part's gate ramp at its track's tick: gate_t along the shape; at its end the next point lands itself */
static void gate_ramp_run(mv_engine_t *e)
{
    uint32_t i;
    for (i = 0; i < 2u; i++) {
        mv_part_t *P = &e->part[i];
        mv_ramp_t *r = &P->gramp;
        const mv_seq_track_t *T = &e->seq.t[P->gramp_trk & 1u];
        uint32_t len = T->len, pos = T->tick, el;
        if (!r->used) continue;
        if (!e->seq_live || !len || r->t0 >= len || pos >= len) { r->used = 0; continue; }
        el = (pos + len - r->t0) % len;
        if (el >= r->dur) { r->used = 0; continue; }
        P->gate_t = (uint8_t)mv_ramp_value(r->v0, r->v1, el * MV_RAMP_ONE / r->dur, r->shape);
    }
}
#endif

static void seq_emit(void *ctx, uint32_t part, uint32_t note, uint32_t vel)
{
    mv_engine_t *e = (mv_engine_t *)ctx;
    const int both = e->seq_both >> (part & 1u) & 1u;   /* (TARGET BOTH: the other part too, Kris 16 Dec) */
    if (vel & MV_SEQ_PT) {
        if ((note & 127u) == MV_SEQ_GATE_CC) {   /* SEQ GATE: taken here, at its tick (no main-loop wait) */
            gate_point(e, part & 1u, part & 1u, vel & 127u);
            if (both) gate_point(e, (part & 1u) ^ 1u, part & 1u, vel & 127u);
            return;
        }
        uint32_t w = e->au_out_w;
        if (w - e->au_out_r < MV_AUQ) {         /* (full: dropped) */
            uint32_t t = e->seq.t[part & 1u].tick;   /* (the tick it plays at: its own, offset and so SHAPE in it) */
            e->au_out[w & (MV_AUQ - 1u)] = t << 17 | (part & 1u) << 14 | (note & 127u) << 7 | (vel & 127u);
            e->au_out_w = w + 1u;               /* published after the slot is written */
        }
        return;
    }
    ev_play(e, part, note, vel & 127u);
    if (both) ev_play(e, (part & 1u) ^ 1u, note, vel & 127u);
}

void mv_engine_gate(mv_engine_t *e, uint32_t part, uint32_t val)
{
    e->part[part & 1u].gramp.used = 0;          /* (a CC 85 from outside: no sequencer ramp under it) */
    e->part[part & 1u].gate_t = (uint8_t)(val > 127u ? 127u : val);
}

int mv_engine_knob(mv_engine_t *e, uint32_t part, uint32_t cc, uint32_t val)
{
    uint32_t w = e->au_in_w, p = part & 1u;
    if (!e->seq_run || cc > 127u || val > 127u) return 0;
    if (!(e->seq_arm >> p & 1u)) {              /* playing, not recording: the knob wins until bar 1 */
        e->au_take[p][cc >> 3] |= (uint8_t)(1u << (cc & 7u));
        e->au_take_w[p] = e->seq.t[p].wraps;
        return 0;
    }
    if (w - e->au_in_r >= MV_AUQ) return 1;     /* (full: this move dropped; the next one carries on) */
    e->au_in[w & (MV_AUQ - 1u)] = (uint16_t)((part & 1u) << 14 | cc << 7 | val);
    e->au_in_w = w + 1u;
    return 1;
}

int32_t mv_engine_point(mv_engine_t *e)
{
    uint32_t r = e->au_out_r;
    int32_t v;
    if (r == e->au_out_w) return -1;
    v = e->au_out[r & (MV_AUQ - 1u)];
    e->au_out_r = r + 1u;
    return v;
}

/* the sequencer, a block at a time (beside the arp, before the voices render it): the main loop's requests
 * (start / stop, a restart, CLEAR, a track disarmed), then its notes. Stopped and with nothing asked: nothing done.
 * at: the block's first frame in the render call (the metronome's click starts there).
 * COUNT-IN (Kris 3 Dec, B4): REC from stopped on the panel's own clock (not a MIDI START, not a DAW's position) with
 * COUNT-IN 1 BAR clicks a bar first; the transport starts after it (bar 1 then, its keys written from there). Until
 * then the sequencer stays stopped (keys play, nothing is written). PLAY in the count stops it; REC off in it: no
 * count left, the transport starts at once (as PLAY) */
static void seq_block(mv_engine_t *e, uint32_t n, uint32_t at)
{
    uint32_t run = e->seq_run != 0u, arm, i, t0;
    if (!run) e->ck_pre = 0;
    else if (!e->seq_live && !e->ck_pre && e->ckb[MV_CK_COUNT] && !e->seq_ext && !e->seq_at && (e->seq_arm & 3u)) {
        e->ck_pre = MV_CK_BEATS; e->ck_acc = 0;  /* the count's first beat: now */
        mv_click_hit(&e->click, 1, e->ckb[MV_CK_LEVEL], at);
    } else if (e->ck_pre) {
        uint32_t beat = e->arp_beat ? e->arp_beat : 22050u;
        e->ck_acc += n;
        if (e->ck_acc >= beat) {
            e->ck_acc -= beat;
            if (--e->ck_pre) mv_click_hit(&e->click, 0, e->ckb[MV_CK_LEVEL], at);   /* (0: bar 1, the sequencer's click) */
        }
        if (e->ck_pre && !(e->seq_arm & 3u)) e->ck_pre = 0;   /* REC off in the count: the transport starts as PLAY */
    }
    if (e->ck_pre) run = 0;                     /* counting: the sequencer waits */
    arm = run ? e->seq_arm & 3u : 0u;
    if (run != e->seq_live || (run && (e->seq_restart || e->seq_at))) {
        if (e->seq_live) mv_seq_stop(&e->seq, e->seqb, seq_emit, e);   /* its notes end, held recordings close */
        if (run && e->seq_at) mv_seq_locate(&e->seq, e->seqb, e->seq_at - 1u, seq_emit, e);   /* a DAW's position */
        else if (run) mv_seq_start(&e->seq);    /* bar 1 */
        if (run && !e->seq_live && !e->seq_ext) e->arp_start = 1;   /* PLAY: a held arp from step 1 with it (Kris 29 Dec
                                                   2026; a clock's START asks for it itself) */
        if (!run) {                             /* stopped: SEQ GATE open, its ramps gone */
            e->part[0].gate_t = e->part[1].gate_t = 127u; e->part[0].gramp.used = e->part[1].gramp.used = 0;
        }
        e->seq_live = (uint8_t)run;
        e->seq_restart = 0; e->seq_at = 0;
        e->seq_armed = 0;                       /* (stopped: nothing is armed; started: armed again just below) */
    }
    if (e->seq_load && (!e->seq_lwrap || !e->seq_live || !e->seq.t[((uint32_t)e->seq_load - 1u) & 1u].tick)) {
                                                /* a clip LOADed (phase 3): into its track, running or not; a factory
                                                   one played from flash (Kris 7 Nov, 1a). seq_lwrap: while running,
                                                   at the track's loop start (tick 0 next: nothing of it played yet) */
        uint32_t part = ((uint32_t)e->seq_load - 1u) & 1u;
        if (e->seq_lwrap && e->seq_live && (e->seq.t[part].dirty || ((e->seq_armed | e->seq_lhold) >> part & 1u))) {
            e->seq_ldrop = 1; e->seq_llen = 0;  /* recorded into / edited while it waited: not loaded over (Kris 17
                                                   Dec: unsaved work is kept) */
            e->seq_lwrap = 0; e->seq_load = 0;
        } else {
            if (e->seq_llen) { e->seqb[MV_SQ_LEN(part)] = e->seq_llen; e->seq_llen = 0; }
            if (e->seq_lrom) mv_seq_load_rom(&e->seq, part, e->seq_lrom, e->seq_lbytes, e->seq_ln, e->seq_lroot, seq_emit, e);
            else if (e->seq_lkind == MV_SEQL_EDIT) mv_seq_edit(&e->seq, part, e->seq_lbuf, e->seq_ln, e->seq_lroot, seq_emit, e);
            else {
                mv_seq_load(&e->seq, part, e->seq_lbuf, e->seq_ln, e->seq_lroot, seq_emit, e);
                e->seq.t[part].dirty = (uint8_t)(e->seq_lkind == MV_SEQL_PAGE);
            }
            e->part[part].gate_t = 127u; e->part[part].gramp.used = 0;   /* (SEQ GATE: open until the clip's next
                                                   point) */
            e->seq_lwrap = 0;
            e->seq_load = 0;
        }
    }
    if ((e->seq_bnext & 0x80u) && !e->seq_load) {   /* TARGET's parts (a program's links): a track whose parts change
                                                   ends its notes first, where they were sent (none left hanging) */
        const uint32_t nb = e->seq_bnext & 3u;
        for (i = 0; i < 2u; i++) if ((e->seq_both ^ nb) >> i & 1u) mv_seq_flush(&e->seq, i, seq_emit, e);
        e->seq_both = (uint8_t)nb; e->seq_bnext = 0;
    }
    for (i = 0; i < 2u; i++) {
        if (e->seq.t[i].rom && e->seq.t[i].rom_n > MV_SEQ_NEV)
            arm &= ~(1u << i);                  /* a flash clip too long for RAM: plays, never records (the panel
                                                   refuses it too: this only guards) */
        if (e->seq_clear[i]) {
            if (e->seq_clear[i] != MV_SQC_NOTES) { e->part[i].gate_t = 127u; e->part[i].gramp.used = 0; }   /* (its
                                                   points gone: SEQ GATE open) */
            mv_seq_clear(&e->seq, i, e->seq_clear[i], seq_emit, e); e->seq_clear[i] = 0;
        }
        if (e->seqb[MV_SQ_MUTE(i)]) { e->part[i].gate_t = 127u; e->part[i].gramp.used = 0; }   /* (muted: its
                                                   points do not play) */
        if ((e->seq_armed >> i & 1u) && !(arm >> i & 1u)) mv_seq_disarm(&e->seq, i);   /* held keys: note-offs */
        if (!(e->seq_armed >> i & 1u) && (arm >> i & 1u) && e->seq.t[i].rom)   /* REC on a factory clip: into RAM
                                                   first (the panel armed it only if it fits) */
            mv_seq_unrom(&e->seq, i);
    }
    e->seq_armed = (uint8_t)arm;
    while (e->au_in_r != e->au_in_w) {          /* knob moves: into the armed track(s) as points */
        uint32_t m = e->au_in[e->au_in_r & (MV_AUQ - 1u)], p = m >> 14 & 1u;
        e->au_in_r++;
        if (e->seq_live && (arm >> p & 1u)) mv_seq_point(&e->seq, p, m >> 7 & 127u, m & 127u);
    }
    /* After a MIDI START the ticks are held to the clock's pulses: the first clock after START is beat 1 (MIDI's
     * rule), so bar 1 waits for it, and pulse p is tick (p - 1) x 4. Otherwise free (TEMPO, or the clock's tempo) */
    t0 = e->seq.ticks;
    if (run && !(e->seq_ext && !e->seq_pulse))
        mv_seq_tick(&e->seq, e->seqb, n, e->arp_beat, e->seq_ext ? (e->seq_pulse - 1u) * 4u : ~0u, seq_emit, e);
    /* the metronome (B2): a beat's tick played this block (ON: running; REC: a track armed too), the bar's first
     * accented. Its tick: the first multiple of a quarter at or after t0, if the ticks got past it */
    if (e->seq_live && (e->ckb[MV_CK_MODE] == MV_CKM_ON || (e->ckb[MV_CK_MODE] == MV_CKM_REC && e->seq_armed))) {
        const uint32_t q = (t0 + MV_SEQ_PPQN - 1u) / MV_SEQ_PPQN;
        if (q * MV_SEQ_PPQN < e->seq.ticks) mv_click_hit(&e->click, q % MV_CK_BEATS == 0u, e->ckb[MV_CK_LEVEL], at);
    }
}

/* PAN placeholder (Kris 1 Nov 2026, option 3: "just put a pan placeholder in"). Byte 58 LFO1 MOD = AUTO pans by
 * LFO1 x byte 52, MANUAL places the voice at byte 52 (spec note 4, to be confirmed on the JE); OFF is tremolo
 * (done in the amp). Until the capture gives the law, every voice sits in the centre and the out stays mono:
 * this returns the position, -32768 (left) .. 0 (centre) .. +32767 (right), and is the one place to fill in. */
static int32_t pan_position(const uint8_t *b, int32_t l1u, int32_t l1g)
{
    (void)b; (void)l1u; (void)l1g;
    return 0;
}

/* NOISE: n frames of white noise (xorshift32, +-1) through the oscillator's own low pass (o = 0 OSC1, 1 OSC2).
 * The filter law is set only when CTRL1 / CTRL2 change. */
static void noise_block(mv_voice_t *p, uint32_t o, uint32_t c1, uint32_t c2, int32_t *out, uint32_t n)
{
    uint32_t i, x = p->nrng;
    c1 &= 127u; c2 &= 127u;
    if (p->nkey[o][0] != c1 || p->nkey[o][1] != c2) {
        mv_flt_lp(&p->nf[o], MV_NOISE_G_Q26[c1], MV_NOISE_R_Q31[c2]);
        p->nkey[o][0] = (uint8_t)c1; p->nkey[o][1] = (uint8_t)c2;
    }
    for (i = 0; i < n; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        out[i] = (int32_t)x >> 16;              /* Q15 */
    }
    p->nrng = x;
    mv_flt_render(&p->nf[o], out, n);
}

/* one control block (MV_CTL frames) of one voice, added into the mono bus */
static void voice_block(mv_engine_t *e, const uint8_t *b, mv_voice_t *p, int32_t *bus, int32_t l1u, int32_t l1g,
                        int32_t l2u, uint32_t wheel, int32_t bend_q8)
{
    int32_t a[MV_CTL], c[MV_CTL];
    int32_t ae, fe, pe, mod, base, p1, p2, code, bal, g1, g2, gain, step, kb, i, rl, re, xk;
    uint32_t w1 = OSC1_W[W1_IX(b[B_OSC1_WAVE])];
    uint32_t w2 = OSC2_W[W2_IX(b[B_OSC2_WAVE])], dest = b[B_MOD_DEST], mode, ssaw, jfbk, hsaw;

    (void)e;                                    /* (the profile build times through it) */
    /* envelopes, levels Q30 */
    mv_env_set(&p->aenv, b[B_AENV_A], b[B_AENV_D], b[B_AENV_S], b[B_AENV_R]);   /* edits follow at once */
    mv_env_set(&p->fenv, b[B_FENV_A], b[B_FENV_D], b[B_FENV_S], b[B_FENV_R]);
    mv_env_set(&p->penv, b[B_PENV_A], b[B_PENV_D], 0, b[B_PENV_D]);
    ae = mv_env_tick(&p->aenv);
    fe = mv_env_tick(&p->fenv);
    pe = mv_env_tick(&p->penv);

    /* pitch (Q8 semitones): common = LFO2 x wheel + bend (both oscillators, always); routed = LFO1 + PITCH ENV,
     * steered by LFO1 & ENV DEST (JT Voice.cpp, G1): OSC1+2 / OSC2 / X-MOD (adds to the X-MOD knob, below) */
    rl = (depth_faded(MV_MOD_Q8, b[B_OSC_LFO1], l1g) * l1u) >> 15;                    /* LFO1, Q8 st */
    re = (int32_t)(((int64_t)(2 * MV_MOD_Q8[b[B_PENV_DEPTH]]) * pe) >> 30);           /* env, 2 x D, Q8 st */
    mod = by_wheel((MV_MOD_Q8[b[B_PITCH_LFO2]] * l2u) >> 15, wheel);
    base = (int32_t)p->note * 256 + mv_shift_q8(b[B_OSC_SHIFT]) + bend_q8 + mod;
    p1 = base + (dest == 0u ? rl + re : 0);
    p2 = base + mv_osc2_q8(b[B_OSC2_RANGE], b[B_OSC2_FINE]) + (dest <= 1u ? rl + re : 0);
    /* X-MOD knob in steps (Q8): the byte, + the routed lanes when DEST = X-MOD (JpModLaw: LFO1 D/16.25 and env
     * D/18 knob steps, i.e. LFO1 semitones x 100 / 16.25, env semitones (2 D / 100) x 100 / 36), 0..127 */
    xk = (int32_t)b[B_XMOD] * 256;
    if (dest == 2u) xk = mv_clamp(xk + (int32_t)(((int64_t)rl * 403298 + (int64_t)re * 182044) >> 16), 0, 127 * 256);
    p1 += p->det_q8; p2 += p->det_q8;           /* UNISON spread (0 outside unison) */
    p->o1.inc = mv_pitch_inc(p1);
    p->o2.inc = mv_pitch_inc(p2);
    if (p->g_on) {                              /* PORTAMENTO: the JT's slew of the note frequency (a fixed fraction
                                                   of the remaining distance a block), applied to both oscillators
                                                   as the ratio of where the slide is to the note it heads for */
        int64_t dl = (int64_t)p->g_tgt - (int64_t)p->g_cur;
        uint32_t ratio;
        if (dl < (int64_t)GLIDE_SNAP && dl > -(int64_t)GLIDE_SNAP) {
            p->g_cur = p->g_tgt; p->g_on = 0;   /* within 0.1 Hz: there */
        } else {
            p->g_cur = (uint32_t)((int64_t)p->g_cur + ((dl * (int64_t)MV_PORTA_Q31[b[B_PORTA_TIME] & 127u]) >> 31));
        }
        /* ratio Q24: fits 32 bits for a slide of up to 8 octaves down (g_cur < 256 g_tgt; the keys span less) */
        ratio = mv_udiv64_32((uint64_t)p->g_cur << 24, p->g_tgt | 1u);
        {
            uint64_t i1 = ((uint64_t)p->o1.inc * ratio) >> 24, i2 = ((uint64_t)p->o2.inc * ratio) >> 24;
            p->o1.inc = i1 > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)i1;   /* (under fs/2) */
            p->o2.inc = i2 > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)i2;
        }
    }

    /* oscillator shapes: CTRL1, with LFO1 x CTRL2 where CTRL2 is that depth (faded like every LFO1 depth) */
    ssaw = b[B_OSC1_WAVE] == 0u;
    jfbk = b[B_OSC1_WAVE] == 3u;
    hsaw = b[B_OSC1_WAVE] == MV_OSC1_HSAW;
    if (w1 == MV_W_WT) {                        /* the bank: TABLE (before its shape; mv_osc holds it in range); its */
        p->o1.wtb = b[B_OSC1_TABLE];            /* WARP and AMOUNT (Kris 11 Dec, warp stage 2) */
        p->o1.wm = b[B_OSC1_WARP]; p->o1.wa = b[B_OSC1_WAMT];
    }
    if (w2 == MV_W_WT) { p->o2.wtb = b[B_OSC2_TABLE]; p->o2.wm = b[B_OSC2_WARP]; p->o2.wa = b[B_OSC2_WAMT]; }
    if (ssaw) mv_ssaw_set(&p->ss, p->o1.inc, b[B_OSC1_C1], b[B_OSC1_C2]);
    else if (jfbk) mv_jfbk_set(&p->fb, p->o1.inc, b[B_OSC1_C1], b[B_OSC1_C2]);
    else if (hsaw) mv_hsaw_set(&p->hs, p->o1.inc, b[B_OSC1_C1], b[B_OSC1_C2], 0u);   /* SPREAD, DENSITY; no SUB knob */
    else if (w1 == MV_W_AJSAW && b[B_OSC1_C2]) {
        /* AJ SAW, the Alpha Juno's law (Kris 11 Dec): PWM RATE (CTRL2) > 0 makes CTRL1 (PW/PWM) the depth: the width
         * sweeps from a plain saw (0) up to CTRL1 and back on the part's PWM triangle; RATE 0: CTRL1 the width */
        const uint32_t c1 = b[B_OSC1_C1] > 127u ? 127u : b[B_OSC1_C1];
        const uint32_t u = (uint32_t)(e->part[p->part].pwm_u + 32768) >> 1;   /* 0..32768 */
        mv_osc_shape(&p->o1, w1, 0u, (int32_t)(c1 * u / 127u));
    } else mv_osc_shape(&p->o1, w1, b[B_OSC1_C1], OSC1_C2LFO[W1_IX(b[B_OSC1_WAVE])]
                      ? (int32_t)(((int64_t)((l1u * (int32_t)b[B_OSC1_C2] * 258) >> 15) * l1g) >> 30) : 0);
    mv_osc_shape(&p->o2, w2, b[B_OSC2_C1], OSC2_C2LFO[W2_IX(b[B_OSC2_WAVE])]
                 ? (int32_t)(((int64_t)((l1u * (int32_t)b[B_OSC2_C2] * 258) >> 15) * l1g) >> 30) : 0);

    /* balance (JT mix.balance: linear, both full at the centre), Q15 */
    bal = (int32_t)b[B_BALANCE] - 64;
    g1 = bal > 0 ? (32767 * (63 - bal)) / 63 : 32767;
    g2 = bal < 0 ? (32767 * (64 + bal)) / 64 : 32767;

#if MV_PROFILE
    uint32_t pt0 = mv_prof_ticks(), pt1;
#endif
    /* OSC1 / OSC2 coupling (JP-8000 manual p.59; JT OscSection, JpXmod): render only what is heard or used */
    {
        uint32_t own = ssaw || jfbk || hsaw;    /* SUPER SAW / FEEDBACK / HYPERSAW: no sync, X-MOD */
        uint32_t ring = b[B_RING] != 0u, sync = b[B_OSC2_SYNC] != 0u && !own;
        uint32_t xmod = xk > 0 && !own;
        uint32_t need2 = g2 > 0 || ring || xmod, need1 = g1 > 0 || ring;

        if (need2 && b[B_OSC2_WAVE] == 3u) {
            noise_block(p, 1u, b[B_OSC2_C1], b[B_OSC2_C2], c, MV_CTL);   /* (no phase: sync does not act) */
        } else if (need2) {
            if (sync) {                         /* the clock: OSC1's unmodulated phase, wraps reset OSC2 */
                uint32_t rst[MV_CTL], clk, inc1 = p->o1.inc, r16;
                if (!p->sync_live) p->clk = p->o1.ph;   /* entering sync: start the clock at OSC1 */
                /* OSC2 / OSC1 step ratio (Q16, < 2^16 for any two playable pitches): after a wrap the clock
                 * is clk into OSC1's cycle, which is clk / inc1 frames, i.e. OSC2's phase clk x inc2 / inc1 */
                r16 = inc1 ? mv_udiv64_32((uint64_t)p->o2.inc << 16, inc1 | 1u) : 0u;
                clk = p->clk;
                for (i = 0; i < (int32_t)MV_CTL; i++) {
                    uint32_t c0 = clk;
                    clk += inc1;
                    rst[i] = clk < c0 ? (uint32_t)(((uint64_t)clk * r16) >> 16) : MV_NO_RESET;
                }
                p->clk = clk;
                mv_osc_render_sync(&p->o2, w2, c, MV_CTL, rst);
            } else {
                mv_osc_render(&p->o2, w2, c, MV_CTL);
            }
        }
        p->sync_live = (uint8_t)sync;
        if (need1 && b[B_OSC1_WAVE] == 2u) {
            noise_block(p, 0u, b[B_OSC1_C1], b[B_OSC1_C2], a, MV_CTL);   /* (no phase: X-MOD does not act) */
        } else if (need1) {
            if (xmod) {                         /* through-zero linear FM of OSC1 by OSC2, Hz-fixed depth */
                int32_t d[MV_CTL], sc;
                uint32_t wb = b[B_OSC2_WAVE];
                if (wb == 0u) {                 /* pulse: by width, not by sync. |2 pw - 1| = |pw - 2^31| / 2^31 */
                    uint32_t pw = p->o2.pw, dv = pw >= 0x80000000u ? pw - 0x80000000u : 0x80000000u - pw;
                    sc = XMOD_P50_Q16 - (int32_t)(((uint64_t)XMOD_PSL_Q16 * (dv >> 15)) >> 16);
                } else {
                    sc = wb == 1u ? XMOD_SAW_Q16 : 65536;   /* saw 0.5; triangle, noise and SINE: 1 (unmeasured) */
                    if (sync) sc = (sc * XMOD_SYNC_Q16) >> 16;
                }
                {   /* the deviation at OSC2 = +-1, Q32: 69 Hz x knob steps x scale (<= 8.5e8) */
                    int32_t full = (int32_t)(((((uint64_t)XMOD_STEP_Q32 * (uint32_t)xk) >> 8) * (uint32_t)sc) >> 16);
                    for (i = 0; i < (int32_t)MV_CTL; i++) d[i] = (int32_t)(((int64_t)full * c[i]) >> 15);
                }
                mv_osc_render_fm(&p->o1, w1, a, MV_CTL, d);
            } else if (ssaw) {
                mv_ssaw_render(&p->ss, a, MV_CTL);
            } else if (jfbk) {
                mv_jfbk_render(&p->fb, a, MV_CTL);
            } else if (hsaw) {
                mv_hsaw_render(&p->hs, a, MV_CTL);
            } else {
                mv_osc_render(&p->o1, w1, a, MV_CTL);
            }
        }
        /* the mix: OSC1 x g1 + (RING ? OSC1 x OSC2 : OSC2) x g2 (on the JP the ring product replaces OSC2) */
        if (!need1) for (i = 0; i < (int32_t)MV_CTL; i++) a[i] = 0;
        if (!need2) for (i = 0; i < (int32_t)MV_CTL; i++) c[i] = 0;
        if (ring) for (i = 0; i < (int32_t)MV_CTL; i++) c[i] = (int32_t)(((int64_t)a[i] * c[i]) >> 15);
        for (i = 0; i < (int32_t)MV_CTL; i++) a[i] = (int32_t)(((int64_t)a[i] * g1 + (int64_t)c[i] * g2) >> 15);
    }

#if MV_PROFILE
    pt1 = mv_prof_ticks();
    e->prof_osc += pt1 - pt0;
#endif
    /* filter: mode and knob bytes (control plane, only on a change), then the modulated cutoff code. FILTER TYPE 3+
     * (JT-80x0's own, mv_fltx.h) run below instead; without MV_FLT_X (the dock, VIBE, Melodee) they play the JP's LPF */
    mode = (b[B_FLT_TYPE] == 0u ? MV_FLT_HP24 : b[B_FLT_TYPE] == 1u ? MV_FLT_BP24 : MV_FLT_LP24) + (b[B_FLT_SLOPE] ? 0u : 1u);
    if (p->flt_key[0] != mode || p->flt_key[1] != b[B_RESO] || p->flt_key[2] != b[B_CUTOFF]) {
        if (p->flt_key[0] != mode) mv_flt_reset(&p->flt);
        mv_flt_set(&p->flt, mode, b[B_RESO], b[B_CUTOFF]);
        p->flt_key[0] = (uint8_t)mode; p->flt_key[1] = b[B_RESO]; p->flt_key[2] = b[B_CUTOFF];
    }
    kb = (int32_t)b[B_KEYFOLLOW] - 64;
    /* LFOs: Q8 semitones on the LFO curve (scene 19: +32 = +-0.66 oct), converted to codes below */
    mod = ((depth_faded(MV_MOD_Q8, b[B_FLT_LFO1], l1g) * l1u) >> 15)
        + by_wheel((MV_MOD_Q8[b[B_FLT_LFO2]] * l2u) >> 15, wheel);
    /* FILTER ENV: already in cutoff codes Q8 (+63 = 124 codes at full env, JE scene 17; Kris 2 Nov, option 1) */
    code = (int32_t)(((int64_t)MV_FENV_Q8[b[B_FENV_DEPTH]] * fe) >> 30) + (int32_t)(((int64_t)mod * SEMI_TO_CODE_Q16) >> 16);
    /* OCT CTRL (the JT's filter.octave_control; Kris 2 Dec, proposal 1b): the ENV and both LFOs x (127 - byte) / 127.
     * Byte 0 (every JP patch: 127 shown, 10.4 octaves at full ENV DEPTH) skips the multiply: exactly the JP's law.
     * 33026 / 2^22 = 1 / 127 to 1e-6 (no division) */
    if (b[B_OCT_CTRL]) code = (int32_t)(((int64_t)code * (127 - (int32_t)b[B_OCT_CTRL]) * 33026) >> 22);
    code += (int32_t)b[B_CUTOFF] * 256
          + (int32_t)(((int64_t)kb * ((int32_t)p->note - 60) * (kb >= 0 ? KEY_POS_Q16 : KEY_NEG_Q16)) >> 16);
#if MV_FLT_X
    if (b[B_FLT_TYPE] >= MV_FLTX_SH101)        /* the cutoff code as a MIDI note (Q8): one cutoff law for all types */
        mv_fltx_render(&p->fx, b[B_FLT_TYPE], b[B_FLT_SLOPE], b[B_RESO],
                       MV_FLT_ST64_Q8 + (int32_t)(((int64_t)(code - 64 * 256) * CODE_TO_SEMI_Q16) >> 16), a, MV_CTL);
    else
#endif
    {
        mv_flt_cutoff(&p->flt, code);
        mv_flt_render(&p->flt, a, MV_CTL);
    }
#if MV_PROFILE
    e->prof_flt += mv_prof_ticks() - pt1;
#endif

    /* amp, Q15: LEVEL x A-ENV x the LFO1 tremolo x the LFO2 tremolo (x wheel). Tremolo only dips (Kris 18 Dec 2026,
     * claude/jt80x0-output-level-proposal-2026-12-18.md): 1 - (|I| - I u) / 2, from 1 (LEVEL, the peak) down to 1 - |I|
     * (full depth: silence), I the depth's index (JpModLaw), u the LFO (+-1); the sign of I sets the phase, as before.
     * It was 1 + I u (peaks +6 dB over LEVEL at full depth) */
    gain = (int32_t)(((int64_t)b[B_AMP_LEVEL] * 258 * (ae >> 15)) >> 15);           /* level / 127 x env */
    if (b[B_PAN_MODE] == 0u && b[B_AMP_LFO1] != 64u) {
        const int32_t ix = depth_faded(MV_AMP_IDX_Q15, b[B_AMP_LFO1], l1g);
        gain = (int32_t)(((int64_t)gain * trem_q15(ix < 0 ? -ix : ix, (ix * l1u) >> 15)) >> 15);
    }
    if (b[B_AMP_LFO2] != 64u && wheel) {
        const int32_t ix = MV_AMP_IDX_Q15[b[B_AMP_LFO2]];
        gain = (int32_t)(((int64_t)gain * trem_q15(by_wheel(ix < 0 ? -ix : ix, wheel), by_wheel((ix * l2u) >> 15, wheel)))
                         >> 15);
    }
    gain = mv_clamp(gain, 0, 65535);
    step = mv_ramp_step(p->gain, gain, LOG2_CTL);   /* across the block: no zipper */
    {
        int32_t g = p->gain;
        uint32_t sh = b[B_PATCH_GAIN] > 2u ? 0u : b[B_PATCH_GAIN];   /* 0 / +6 / +12 dB */
        for (i = 0; i < (int32_t)MV_CTL; i++) {
            int32_t y;
            g += step;
            /* x gain (Q15), x the JT voice gain 1/8 (>> 3), x the patch gain */
            y = (int32_t)(((int64_t)a[i] * g) >> (18 - sh));
            bus[i] += y;
        }
    }
    p->gain = gain;
    (void)pan_position(b, l1u, l1g);            /* PAN placeholder: centre (see pan_position) */
}

void mv_tone(mv_engine_t *e, int32_t *bus, uint32_t n, uint32_t tb, uint32_t tt)
{
    const uint32_t ab = MV_TONE_BASS_A_Q31[tb & 127u], at = MV_TONE_TREB_A_Q31[tt & 127u];
    const int32_t db = MV_TONE_BASS_D_Q16[tb & 127u], dt = MV_TONE_TREB_D_Q16[tt & 127u];
    const int32_t db0 = e->tone_ready ? e->tone_db : db, dt0 = e->tone_ready ? e->tone_dt : dt;
    const int32_t sdb = (db - db0) / (int32_t)n, sdt = (dt - dt0) / (int32_t)n;   /* a sample's step (32-bit) */
    int32_t sb = e->tone_b, st = e->tone_t;
    uint32_t i;
    /* the gains ramp across the block from the last block's (Kris 22 Nov: CONTROL moves BASS and TREBLE fast; a step
     * a block clicked). Unchanged gains: the same samples as before */
    e->tone_db = db; e->tone_dt = dt; e->tone_ready = 1;
    if (tb == 64u && tt == 64u) return;         /* flat: not calculated (the states hold; both are LPs of the
                                                   signal, so they catch up within a few ms when used again) */
    for (i = 0; i < n; i++) {
        int32_t x = bus[i] * 512, vb, vt, lb, lt;   /* Q15 -> Q24 */
        const int last = i + 1u == n;            /* (the block ends on the new gains exactly) */
        const int32_t gb = db0 == db || last ? db : db0 + sdb * (int32_t)(i + 1u);
        const int32_t gt = dt0 == dt || last ? dt : dt0 + sdt * (int32_t)(i + 1u);
        int64_t y;
        vb = (int32_t)(((int64_t)(x - sb) * ab) >> 31); lb = sb + vb; sb = lb + vb;   /* TPT one-pole LPs */
        vt = (int32_t)(((int64_t)(x - st) * at) >> 31); lt = st + vt; st = lt + vt;
        y = (int64_t)x + (((int64_t)gb * lb + (int64_t)gt * (x - lt)) >> 16);        /* + (G-1) LP, + (G-1) HP */
        y >>= 9;                                /* Q15; bass +63 is +27 dB: bounded to the int32 bus */
        bus[i] = y > 0x3FFFFFFF ? 0x3FFFFFFF : y < -0x3FFFFFFF ? -0x3FFFFFFF : (int32_t)y;
    }
    e->tone_b = sb; e->tone_t = st;
}

/* OUT GAIN (Kris 18 Dec 2026, option 2 of claude/jt80x0-output-level-proposal-2026-12-18.md): one block of L R
 * (Q15, not yet limited) x 1, x 1.4125 (+3 dB) or x 2 (+6 dB). The voices keep their 1/8 (the filters, DISTORTION and
 * the delay's feedback see the levels they were voiced at); the FX limiter after this holds the peaks to 0.97 FS */
#if !MV_MELODEE
static void out_gain(uint32_t g, int32_t *lr)
{
    static const int32_t G_Q15[MV_OUTG_N] = {32768, 46286, 65536};   /* 10^(dB / 20) x 32768 */
    uint32_t i;
    int32_t m;
    if (g == MV_OUTG_0DB || g >= MV_OUTG_N) return;   /* 0 dB: the samples as before */
    m = G_Q15[g];
    for (i = 0; i < 2u * MV_CTL; i++) {
        const int64_t y = ((int64_t)lr[i] * m) >> 15;
        lr[i] = y > 0x3FFFFFFF ? 0x3FFFFFFF : y < -0x3FFFFFFF ? -0x3FFFFFFF : (int32_t)y;   /* (the bus's bound, as TONE) */
    }
}
#endif

/* BALANCE (the JT's law, full at the centre): LOWER at unity 0..64, out by 127; UPPER at unity 64..127, out by 0 */
static int32_t bal_gain(uint32_t bal, uint32_t pi)
{
    bal &= 127u;
    if (pi == MV_PART_LO) return bal <= 64u ? 32768 : (int32_t)((127u - bal) * 32768u / 63u);
    return bal >= 64u ? 32768 : (int32_t)(bal * 32768u / 64u);
}

void mv_engine_sync(mv_engine_t *e)
{
    uint32_t i, beat = e->arp_beat;
    for (i = 0; i < 2u; i++) {
        uint32_t s = e->perf[MV_PF_SYNC(i)], was = e->sync_beat[i];
        uint32_t d = beat > was ? beat - was : was - beat;   /* how far the beat has moved since the last step */
        /* Nothing to do when the byte is the same and either it is OFF or the beat is within 1/512 of the one the
         * step was made for. 1/512 (0.2 %, 0.24 BPM at 120) is above the MIDI clock's ms jitter, even averaged over
         * 4 quarters (about 11 samples at 130 BPM, 0.05 %), and far below a hearable LFO rate change: the LFO is
         * free-running (no phase to keep), so holding the step a hair off the tempo costs nothing. */
        if (s == e->sync_s[i] && (!s || d <= (was >> 9))) continue;
        e->sync_s[i] = (uint8_t)s;
        e->sync_beat[i] = beat;
        e->lfo1_sync_inc[i] = s ? mv_lfo_sync_inc(s, beat) : 0u;   /* (one 32-bit store: the ISR reads it whole) */
    }
    {   /* DELAY SYNC and CHORUS SYNC RATE (Kris 7 Nov, 4a 5a): UPPER's, as the FX chain is UPPER's (render). The same
         * rule as LFO1: a divide only when a byte changes, or the beat moves past 1/512 while a value depends on it */
        uint32_t ds = e->perf[MV_PF_DSYNUP], cs = e->perf[MV_PF_CSYNUP], was = e->fx_beat, tk;
        uint32_t d = beat > was ? beat - was : was - beat;
        int timed;
        if (ds >= MV_DSYNC_N) ds = 0;           /* (mv_prog refuses these; held here too: the ISR trusts the words) */
        if (cs >= MV_CSYNC_N) cs = 0;
        timed = ds || (cs && cs != MV_CSYNC_LFO1);
        if (ds == e->fx_ds && cs == e->fx_cs && (!timed || d <= (was >> 9))) return;
        e->fx_ds = (uint8_t)ds; e->fx_cs = (uint8_t)cs; e->fx_beat = beat;
        /* the delay: one note value = ticks x beat / 24 samples, Q12 = ticks x beat x 512 / 3, rounded. ticks x beat
         * <= 48 x a 40 BPM beat (66 150) = 3.2 M; past 25 M (a 5 BPM clock) the quotient leaves 32 bits: then the
         * longest word, which mv_fx holds at the line anyway */
        tk = mv_sync_ticks(ds) * beat;
        e->fx_dtap = !tk ? 0u : tk > 25000000u ? 0xFFFFFFFEu : mv_udiv64_32((uint64_t)tk * 512u + 1u, 3u);
        /* the chorus: one LFO cycle = ticks x beat / 24 samples, step = 2^32 x 24 / (ticks x beat), rounded */
        tk = mv_sync_ticks(cs) * beat;
        e->fx_minc = cs == MV_CSYNC_LFO1 ? MV_FX_MINC_LFO1 : !tk ? 0u : mv_udiv64_32((24ull << 32) + tk / 2u, tk);
    }
}

/* ---- the second core (mv_dsp.c on the chip: Melodee's audio worker). Each block, every other sounding voice goes
 * to CPU1, which sums it into the job's own lines while CPU0 renders the rest; CPU0 then adds them. The sums are
 * integers, so the output is the same as one core's, whatever the split. A voice belongs to CPU1 only between the
 * submit and the join; voice_block reads the engine and the part's bytes, writes only its voice and the bus it is
 * given. Without a second core (the host, the dock, a retired CPU1) the submit says no and CPU0 renders them all.
 * MV_PAR_TEST (the host's check) runs the job at once in the submit, to take the split path. */
#ifndef MV_PAR_SUBMIT
#ifdef MV_PAR_TEST
#define MV_PAR_SUBMIT(fn, ctx) ((fn)(ctx), 1)
#else
#define MV_PAR_SUBMIT(fn, ctx) ((void)(fn), (void)(ctx), 0)
#endif
#define MV_PAR_JOIN() 1
#define MV_PAR_CHECK() ((void)0)
#endif
#if MV_PROFILE && defined(MELODEE_DUAL_CORE) && MELODEE_DUAL_CORE
#error "MV_PROFILE's prof_osc/prof_flt race across the two cores: profile one core (DINGHY_DEFS=-DMELODEE_DUAL_CORE=0)"
#endif
/* the bytes voice p plays (core: 0 CPU0, 1 CPU1, each its own copy): its part's (pb) unless the part's voices take
 * their own velocity (vsw), then the core's copy of the part's bytes with the 40 morph-able ones for p->vel. The
 * copy's other bytes were made from raw this block (mv_engine_render) */
static const uint8_t *voice_bytes(uint32_t core, uint32_t pi, const uint8_t *raw, const uint8_t *pb, uint32_t vsw,
                                  uint32_t ctl, const mv_voice_t *p)
{
    uint8_t *vb = mv_vview[core][pi];
    if (!vsw) return pb;
    morph_set(vb, raw, ctl, p->vel);
    return vb;
}

typedef struct {
    mv_engine_t *e;
    const uint8_t *pb[2];                       /* each part's bytes as it plays them (part_b, or its view) */
    const uint8_t *raw[2];                      /* part_b(e, MV_PART_UP), part_b(e, MV_PART_LO) */
    uint8_t vsw[2], ctl[2];                     /* a part's voices take their own velocity (JP VELOCITY); its CONTROL */
    int32_t l1u[2], l1g[2], l2u[2], bend_q8[2];
    uint32_t wheel, n, mix;
    uint8_t idx[MV_NV];
    int32_t bus[MV_CTL], lbus[MV_CTL];          /* CPU1's own lines: UPPER (and LOWER when mix) */
} par_job_t;
static par_job_t par_job __attribute__((aligned(32)));
static void par_run(void *ctx)                  /* (CPU1) */
{
    par_job_t *j = (par_job_t *)ctx;
    int32_t *ob[2] = {j->bus, j->mix ? j->lbus : j->bus};
    uint32_t i;
    for (i = 0; i < MV_CTL; i++) { j->bus[i] = 0; j->lbus[i] = 0; }
    for (i = 0; i < j->n; i++) {
        mv_voice_t *v = &j->e->v[j->idx[i]];
        uint32_t pi = v->part;
        voice_block(j->e, voice_bytes(1u, pi, j->raw[pi], j->pb[pi], j->vsw[pi], j->ctl[pi], v), v, ob[pi],
                    j->l1u[pi], j->l1g[pi], j->l2u[pi], j->wheel, j->bend_q8[pi]);
    }
}

#if !MV_MELODEE                                 /* (Melodee's host silences its modules itself) */
void mv_engine_all_off(mv_engine_t *e)
{
    e->seq_run = 0; e->seq_arm = 0; e->seq_ext = 0;   /* (seq_block stops it: its notes end, a recording closes) */
    e->all_off = 1;
}
static void all_off_run(mv_engine_t *e)         /* the ISR's half, before the key queue */
{
    uint16_t ev[MV_ARP_EVMAX];
    uint32_t i;
    e->ev_r = e->ev_w;                          /* (keys still queued: never struck) */
    (void)mv_arp_stop(&e->arp, ev);             /* its keys forgotten; its notes go with the voices below */
    for (i = 0; i < MV_NV; i++) { e->v[i].gate = 0; mv_env_fade(&e->v[i].aenv); }
    for (i = 0; i < 2u; i++) { e->part[i].nstack = 0; e->part[i].uni_note = -1; }
    e->all_off = 0;
}
#endif

void mv_engine_render(mv_engine_t *e, int32_t *out, uint32_t n)
{
    const uint8_t *b;                           /* UPPER as it plays: the shared FX chain's bytes */
    const uint8_t *pv[2], *raw[2];              /* each part's bytes as it plays them; its own */
    uint32_t vsw[2], ctl[2];
    uint32_t k, v, i, wheel = e->wheel > 127u ? 127u : e->wheel;
    slice(e);                                   /* the parts' voices (only when the cut moved) */
    e->smp += n;                                /* (GLIDE CHORD's clock) */
#if !MV_MELODEE
    if (e->all_off) all_off_run(e);
#endif
    mv_ev_drain(e);
    MV_PAR_CHECK();                             /* a CPU1 that faulted or misread since: one core from now */
    for (k = 0; k + MV_CTL <= n; k += MV_CTL) {
        int32_t l1u[2] = {0, 0}, l1g[2] = {0, 0}, l2u[2] = {0, 0}, bend_q8[2] = {0, 0};
        int any = 0;
        {   /* CONTROL, smoothed a block at a time (time constant 24 blocks, ~9 ms): a lean on a key moves the 40
             * parameters in small steps, not jumps. 0 stays exactly 0 */
            const int32_t tgt = (int32_t)(e->ctl > 127u ? 127u : e->ctl) << 8;
            e->ctl_s += (tgt - e->ctl_s) / 24;
        }
        for (i = 0; i < 2u; i++) {              /* JP CONTROL and VELOCITY: each part's bytes as it plays them (both
                                                   off: the patch's own, nothing copied) */
            const uint8_t *r = part_b(e, i);
            uint32_t c = (uint32_t)((e->ctl_s + 128) >> 8);
            if (r[B_MORPH_BEND] && e->bend14 > 0) {   /* BEND MORPH ON: the bend's upper half morphs too */
                const uint32_t bc = ((uint32_t)e->bend14 * 127u + 4095u) / 8191u;
                if (bc > c) c = bc;
            }
            raw[i] = r; ctl[i] = c;
            vsw[i] = e->pvelo && r[B_VELO_SW];
            if (c || vsw[i]) {
                morph_copy(mv_pview[i], r);
                morph_set(mv_pview[i], r, c, vsw[i] ? e->part[i].vel_last : 0u);
                pv[i] = mv_pview[i];
                if (vsw[i]) { morph_copy(mv_vview[0][i], r); morph_copy(mv_vview[1][i], r); }   /* (voice_bytes) */
            } else {
                pv[i] = r;
            }
        }
        b = pv[0];
        for (v = 0; v < MV_NV; v++) any |= mv_env_active(&e->v[v].aenv);
        {   /* the FX bytes and the tempo sync (a compare when nothing moved). CHORUS SYNC RATE = LFO1: UPPER's LFO1
             * step a block over MV_CTL frames (last block's: LFO1 is set below; | 1 keeps it synced, never "free") */
            uint32_t minc = e->fx_minc;
            if (minc == MV_FX_MINC_LFO1) minc = (e->part[0].lfo1.inc / MV_CTL) | 1u;
            mv_fx_set(&e->fx, b, minc, e->fx_dtap);
        }
#if !MV_MELODEE
        mv_rv_set(&e->rv, e->rvb);              /* the reverb settings (likewise) */
#endif
#if !MV_MELODEE
        {
            const uint32_t grid = e->arpsync;   /* (SYNC BEAT: the arp after the sequencer) */
            if (!grid) arp_block(e, MV_CTL, 0); /* the arp's notes for this block (it may start a voice) */
            seq_block(e, MV_CTL, k);            /* the sequencer's likewise (and its STOP's note-offs, the click) */
            if (grid) arp_block(e, MV_CTL, 1);
        }
        gate_ramp_run(e);                       /* SEQ GATE's ramps at the tick just played (Kris 21 Dec) */
#endif
        if (!any && (e->arp_live || e->seq_live))   /* (a note either just started) */
            for (v = 0; v < MV_NV; v++) any |= mv_env_active(&e->v[v].aenv);
#if MV_MELODEE
        /* silent: nothing calculated, as the FM-1 renders: it calculates on while the FX ring or its FX limiter holds a
         * block with sound (TONE's tail rings out, the LFOs tick), so the module does the same, the flag set below */
        if (!any && !mv_fx_ringing(&e->fx) && !mv_lim_pending(&e->fxlim)) continue;
#else
        if (!any && !mv_fx_ringing(&e->fx) && !mv_rv_ringing(&e->rv) && !mv_lim_pending(&e->fxlim)) {   /* silent and no tail: nothing calculated
                                                                             (LFO phases pause) */
            if (mv_lim_pending(&e->lim)) mv_lim_block(&e->lim, out + 2u * k);   /* but the limiter's held block out */
            continue;
        }
#endif
        for (i = 0; i < 2u; i++) {              /* each playing part's LFOs and bend (LOWER only when it has voices) */
            const uint8_t *pb = pv[i];
            mv_part_t *P = &e->part[i];
            if (!P->nvp && i) continue;
            mv_lfo1_set(&P->lfo1, pb[B_LFO1_WAVE], pb[B_LFO1_RATE], pb[B_LFO1_FADE]);
            if (e->lfo1_sync_inc[i]) P->lfo1.inc = e->lfo1_sync_inc[i];   /* LFO1 SYNC: the tempo's, RATE ignored */
            mv_lfo2_set(&P->lfo2, MV_LFO_TRI, pb[B_LFO2_RATE]);   /* LFO2: triangle (scene 18) */
            l1u[i] = mv_lfo_tick(&P->lfo1);
            l1g[i] = P->lfo1.gain;
            l2u[i] = mv_lfo_tick(&P->lfo2);
            /* AJ SAW's PWM LFO (Kris 11 Dec): a triangle at PWM RATE (OSC1 CTRL2) on LFO1's rate table (~0.06 Hz at 1,
             * 12 Hz at 102, 27 Hz at 127) until the Alpha Juno's is measured; never keyed, so it runs free; it runs
             * whatever the wave (one add), read only by AJSAW with RATE > 0 */
            mv_lfo1_set(&P->pwm, MV_LFO_TRI, pb[B_OSC1_C2], 0u);
            P->pwm_u = mv_lfo_tick(&P->pwm);
            bend_q8[i] = mv_bend_q8(e->bend14, pb[B_BEND_UP], pb[B_BEND_DOWN]);
        }
        {
            int32_t bus[MV_CTL], lbus[MV_CTL], *pbus[2];
            uint32_t tb = b[B_TONE_BASS] & 127u, tt = b[B_TONE_TREBLE] & 127u;   /* (bytes 0..127) */
            int32_t g[2];
            int mix;                            /* BALANCE off the centre in DUAL / SPLIT: LOWER on its own bus */
            g[0] = e->perf[MV_PF_MODE] == MV_KEY_SINGLE ? 32768 : bal_gain(e->perf[MV_PF_BAL], MV_PART_UP);
            g[1] = e->perf[MV_PF_MODE] == MV_KEY_SINGLE ? 32768 : bal_gain(e->perf[MV_PF_BAL], MV_PART_LO);
            for (i = 0; i < 2u; i++) {          /* SEQ GATE: each part's gain follows its gate a block at a time
                                                   (1/4 of the way: ~1.3 ms), and the bus gain's ramp below takes
                                                   it across the block: no click. Open (32768): nothing changes */
                mv_part_t *P = &e->part[i];
                const uint32_t gd = e->ckb[MV_CK_GDEPTH] <= 127u ? e->ckb[MV_CK_GDEPTH] : 127u;   /* GATE DEPTH (Kris
                                                   21 Dec): the gate's dip scaled; 127 as written, 0 none */
                const uint32_t gt = 127u - (gd * (127u - (P->gate_t <= 127u ? P->gate_t : 127u)) + 63u) / 127u;
                const int32_t tgt = gt >= 127u ? 32768 : (int32_t)gt * 258;
                int32_t gg = P->gate_g;
                if (gg != tgt) {
                    gg += (tgt - gg) / (1 << MV_GATE_SHIFT);
                    if (gg - tgt < (1 << MV_GATE_SHIFT) && tgt - gg < (1 << MV_GATE_SHIFT)) gg = tgt;
                    P->gate_g = gg;
                }
                if (gg != 32768) g[i] = (int32_t)(((int64_t)g[i] * gg) >> 15);
            }
            mix = g[0] != 32768 || g[1] != 32768 || e->part[0].bal_g != 32768 || e->part[1].bal_g != 32768;
            for (i = 0; i < MV_CTL; i++) bus[i] = 0;
            pbus[0] = bus; pbus[1] = bus;       /* at the centre both parts add straight into the bus */
            if (mix) { pbus[1] = lbus; for (i = 0; i < MV_CTL; i++) lbus[i] = 0; }
            {   /* the voices, split across the cores (mv_dsp.c): every other sounding one to CPU1, the rest here */
                uint8_t own[MV_NV];
                uint32_t no = 0, kk = 0;
                int par = 0;
                par_job.n = 0;
                for (v = 0; v < MV_NV; v++)
                    if (mv_env_active(&e->v[v].aenv)) {
                        if (kk++ & 1u) par_job.idx[par_job.n++] = (uint8_t)v;
                        else own[no++] = (uint8_t)v;
                    }
                if (par_job.n) {
                    par_job.e = e;
                    par_job.pb[0] = pv[0]; par_job.pb[1] = pv[1];
                    par_job.raw[0] = raw[0]; par_job.raw[1] = raw[1];
                    par_job.vsw[0] = (uint8_t)vsw[0]; par_job.vsw[1] = (uint8_t)vsw[1];
                    par_job.ctl[0] = (uint8_t)ctl[0]; par_job.ctl[1] = (uint8_t)ctl[1];
                    par_job.l1u[0] = l1u[0]; par_job.l1u[1] = l1u[1];
                    par_job.l1g[0] = l1g[0]; par_job.l1g[1] = l1g[1];
                    par_job.l2u[0] = l2u[0]; par_job.l2u[1] = l2u[1];
                    par_job.bend_q8[0] = bend_q8[0]; par_job.bend_q8[1] = bend_q8[1];
                    par_job.wheel = wheel; par_job.mix = (uint32_t)mix;
                    par = MV_PAR_SUBMIT(par_run, &par_job);
                }
                for (kk = 0; kk < no; kk++) {
                    mv_voice_t *vo = &e->v[own[kk]];
                    uint32_t pi = vo->part;
                    voice_block(e, voice_bytes(0u, pi, raw[pi], pv[pi], vsw[pi], ctl[pi], vo), vo, pbus[pi], l1u[pi],
                                l1g[pi], l2u[pi], wheel, bend_q8[pi]);
                }
                if (!par)
                    for (kk = 0; kk < par_job.n; kk++) {
                        mv_voice_t *vo = &e->v[par_job.idx[kk]];
                        uint32_t pi = vo->part;
                        voice_block(e, voice_bytes(0u, pi, raw[pi], pv[pi], vsw[pi], ctl[pi], vo), vo, pbus[pi],
                                    l1u[pi], l1g[pi], l2u[pi], wheel, bend_q8[pi]);
                    }
                else if (MV_PAR_JOIN()) {       /* (0: CPU1 retired mid-job; its voices' block is dropped) */
                    for (i = 0; i < MV_CTL; i++) bus[i] += par_job.bus[i];
                    if (mix) for (i = 0; i < MV_CTL; i++) lbus[i] += par_job.lbus[i];
                }
            }
            if (mix) {                          /* UPPER x its gain in place, + LOWER x its: each ramped over the
                                                   block from where it was (no zipper on a BALANCE sweep) */
                int32_t gu = e->part[0].bal_g, gl = e->part[1].bal_g;
                int32_t su = (g[0] - gu) / (int32_t)MV_CTL, sl = (g[1] - gl) / (int32_t)MV_CTL;
                for (i = 0; i < MV_CTL; i++) {
                    gu += su; gl += sl;
                    bus[i] = (int32_t)(((int64_t)bus[i] * gu + (int64_t)lbus[i] * gl) >> 15);
                }
            }
            e->part[0].bal_g = g[0]; e->part[1].bal_g = g[1];
#if MV_MELODEE
            {   /* the FX as the FM-1 (no reverb, no limiters: Melodee's) */
                uint32_t nz = 0;
                mv_fx_drive(&e->fx, bus, MV_CTL);   /* DISTORTION (before TONE, as the JT) */
                mv_tone(e, bus, MV_CTL, tb, tt);
                mv_fx_out(&e->fx, bus, out + 2u * k, MV_CTL);   /* MULTI-FX, DELAY -> L R (or mono to both) */
                for (i = 0; i < 2u * MV_CTL; i++) nz |= (uint32_t)out[2u * k + i];
                e->fxlim.pending = (uint8_t)(nz != 0u);   /* (mv_lim_block's own rule: this block held sound) */
            }
#else
            mv_fx_drive(&e->fx, bus, MV_CTL);   /* DISTORTION (before TONE, as the JT) */
            mv_tone(e, bus, MV_CTL, tb, tt);
            mv_fx_out(&e->fx, bus, out + 2u * k, MV_CTL);   /* MULTI-FX, DELAY -> L R (or mono to both) */
            out_gain(e->outg, out + 2u * k);    /* OUT GAIN (Kris 18 Dec): after the FX, so their sound is the same */
            mv_lim_block(&e->fxlim, out + 2u * k);  /* FX LIMITER: 0.97 FS, look-ahead and ramped, never a clamp
                                                       (16 frames late; on every path, so the latency never jumps) */
            mv_rv_process(&e->rv, out + 2u * k, MV_CTL);    /* REVERB on L R, after the limiter (the JT's order) */
            mv_lim_block(&e->lim, out + 2u * k);    /* OUTPUT LIMITER: 0.97 FS at most (16 frames late) */
#endif
        }
    }
#if !MV_MELODEE
    if (mv_click_ringing(&e->click)) mv_click_add(&e->click, out, n);   /* the metronome, after the limiter (B1) */
#endif
}

int mv_engine_sounding(const mv_engine_t *e, uint32_t note)
{
    uint32_t v;
    for (v = 0; v < MV_NV; v++)
        if (e->v[v].gate && e->v[v].note == note) return 1;
    return 0;
}

void mv_engine_lit(const mv_engine_t *e, uint32_t on[4], uint32_t rel[4])
{
    uint32_t i;
    for (i = 0; i < 4u; i++) on[i] = rel[i] = 0;
    for (i = 0; i < MV_NV; i++) {
        const mv_voice_t *v = &e->v[i];
        const uint32_t w = (uint32_t)(v->note >> 5) & 3u, b = 1u << (v->note & 31u);
        if (v->gate) on[w] |= b;                /* held: lit */
        else if (mv_env_active(&v->aenv)) rel[w] |= b;   /* ringing on in its release: the glow */
    }
}

uint32_t mv_engine_active(const mv_engine_t *e)
{
    uint32_t v, n = 0;
    for (v = 0; v < MV_NV; v++) n += (uint32_t)mv_env_active(&e->v[v].aenv);
    return n;
}

int mv_engine_quiet(const mv_engine_t *e)
{
    uint32_t v;
    for (v = 0; v < MV_NV; v++)
        if (mv_env_active(&e->v[v].aenv) || e->v[v].gain) return 0;
#if MV_MELODEE
    return !mv_fx_ringing(&e->fx);              /* (an FX tail still sounds) */
#else
    return !mv_fx_ringing(&e->fx) && !mv_rv_ringing(&e->rv) && !mv_lim_pending(&e->fxlim);   /* a tail still sounds */
#endif
}
