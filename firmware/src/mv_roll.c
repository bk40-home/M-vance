/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance piano roll: implementation (layout, data and redraw rules in mv_roll.h). Main loop only. */
#include "mv_roll.h"

#define RL_Y0 26                                /* the rows: y 26 .. 209 */
#define RL_RH 8
#define RL_H ((int32_t)MV_ROLL_ROWS * RL_RH)    /* 184 */
#define RL_X0 26                                /* the grid: x 26 .. 234 (16 x 13, + its last line) */
#define RL_CW 13
#define RL_KX 17                                /* the keys in the strip (x 0 .. 25): from x 17 */
#define RL_FOOT_Y 220u
#define RL_STEP_TK (MV_SEQ_PPQN / 4u)           /* a column: a 1/16, 24 ticks */
#define RL_SEL 0x40u                            /* span trk: selected in SEQ EDIT */
#define RL_T(s) ((uint32_t)(s)->trk & 1u)       /* a span's track */
#define RL_BLUE RGB(90, 170, 255)               /* LOWER under UPPER (BOTH) */
#define RL_LANE RGB(24, 24, 24)                 /* a white key's row */
#define RL_GSTEP RGB(40, 40, 40)                /* a 1/16 line */
#define RL_GBEAT RGB(96, 96, 96)                /* a beat line */
#define RL_CROW RGB(64, 64, 64)                 /* the line under a C */
#define RL_WKEY RGB(120, 120, 120)              /* the strip's keys */
static const uint8_t RL_BLACK[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
/* the colours a part of the roll is drawn in. MV_UI_KIT 1 (Kris 14 Nov, fm1-port/mvance-kit-ui-plan-2026-11-14.md 6b):
 * the screen kit's theme (mv_kit.c KT), the foot line in its footer; MV_UI_KIT 0: as before, token for token */
#if MV_UI_KIT
#define RL_C_BG KT.bg                           /* behind the rows */
#define RL_C_LANE KT.surf                       /* a white key's row */
#define RL_C_CROW KT.line                       /* the line under a C */
#define RL_C_GSTEP KT.grid                      /* a 1/16 line */
#define RL_C_GBEAT KT.line                      /* a beat line */
#define RL_C_UP KT.theme                        /* the selected track's notes (UPPER's with BOTH) */
#define RL_C_LO KT.accent                       /* LOWER's under UPPER's (BOTH) */
#define RL_C_HEAD KT.text                       /* the playhead */
#define RL_C_CNAME KT.dim                       /* the C names in the strip */
#define RL_C_KLIT KT.theme                      /* a key whose note sounds */
#define RL_C_KBLK KT.line                       /* a black key */
#define RL_C_KWHT KT.dim                        /* a white key */
#define RL_FOOT(s) kit_foot("", (s), KT.dim, "", KT.dim)
#else
#define RL_C_BG C_BLACK
#define RL_C_LANE RL_LANE
#define RL_C_CROW RL_CROW
#define RL_C_GSTEP RL_GSTEP
#define RL_C_GBEAT RL_GBEAT
#define RL_C_UP C_ACC
#define RL_C_LO RL_BLUE
#define RL_C_HEAD C_WHITE
#define RL_C_CNAME C_GRAY
#define RL_C_KLIT C_ACC
#define RL_C_KBLK C_DIM
#define RL_C_KWHT RL_WKEY
#define RL_FOOT(s) draw_text_box(0, RL_FOOT_Y, 240, &FONT_S, (s), C_AMB, 1)
#endif

/* what is shown now: the track(s), the bar, the column playing */
typedef struct {
    uint32_t trk, both;                         /* the selected track (MV_PART_*); BOTH: the other drawn too */
    uint32_t len[2], bar, nbar;                 /* each track's loop (ticks); the bar shown (of trk's), its bars */
    int32_t col;                                /* the 1/16 column playing (-1: stopped, or another bar) */
    uint32_t lo;                                /* the lowest row's note */
    const mv_sed_t *ed;                         /* SEQ EDIT shows (its cursor, its selection), else 0 */
} rl_view_t;

static void note_txt(char *s, uint32_t n)       /* "C#3" (C4 = 60) */
{
    static const char *const NN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const char *c;
    uint32_t i = 0;
    for (c = NN[n % 12u]; *c; c++) s[i++] = *c;
    if (n < 12u) { s[i++] = '-'; s[i++] = '1'; }
    else s[i++] = (char)('0' + n / 12u - 1u);
    s[i] = 0;
}

static char *rl_put(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *rl_num(char *p, uint32_t v)        /* v in decimal */
{
    char t[10];
    uint32_t n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

/* SEQ EDIT's foot line (Kris 16 Dec): STEP n/m, then the cursor's note (pitch, velocity, length in steps), or how
 * many are selected, or EMPTY; TRACK FULL after a key that did not fit; a track that can't be edited says why */
static void edit_foot(mv_roll_t *r, const mv_ui_t *u, const mv_engine_t *e, const rl_view_t *w)
{
    char s[40], nb[8], *p = s;
    uint32_t key = 2166136261u;
    const char *a;
    const mv_sed_t *d = w->ed;
    if (!d) {
        const mv_seq_track_t *T = &e->seq.t[w->trk];
        p = rl_put(p, T->rom && T->rom_n > MV_SEQ_NEV ? "OVER 256 NOTES: PLAY ONLY" : "SEQ EDIT");
    } else {
        const uint32_t nsel = mv_sed_nsel(d);
        p = rl_put(p, "STEP "); p = rl_num(p, d->pos / d->grid + 1u); p = rl_put(p, "/"); p = rl_num(p, d->L / d->grid);
        p = rl_put(p, "  ");
        if (d->full) p = rl_put(p, "TRACK FULL");
        else if (d->cur >= 0 && nsel == 1u) {
            const mv_sed_note_t *n = &d->n[d->cur];
            note_txt(nb, n->note); p = rl_put(p, nb);
            p = rl_put(p, " V"); p = rl_num(p, n->vel);
            p = rl_put(p, " L");
            if (n->len < d->grid) p = rl_put(p, "<1");
            else { if (n->len % d->grid) p = rl_put(p, "~"); p = rl_num(p, (n->len + d->grid / 2u) / d->grid); }
        } else if (nsel) { p = rl_num(p, nsel); p = rl_put(p, " SELECTED"); }
        else p = rl_put(p, "EMPTY");
    }
    (void)u;
    for (a = s; *a; a++) key = (key ^ (uint8_t)*a) * 16777619u;
    if (key != r->foot_key) { r->foot_key = key; RL_FOOT(s); }
}

void mv_roll_init(mv_roll_t *r)
{
    r->ver = 0; r->len[0] = r->len[1] = 0; r->valid = 0; r->nsp = 0;
    r->grid_key = r->keys_key = r->foot_key = ~0u; r->ph = -1; r->shown = 0xFF; r->sver = ~0u;
    r->fver = ~0u; r->legend = 0;
}

/* one event into the spans (k: its track; pass 0 opens and closes, pass 1 only closes: a note-off before its note-on
 * in the list ends a note held over the loop's end, its end then in the second pass: b = tick + len). Events past
 * the loop (LENGTH shortened): not shown */
static void snap_ev(mv_roll_t *r, uint16_t *open, uint32_t k, uint32_t pass, uint32_t len, uint32_t t, uint32_t note,
                    uint32_t vel)
{
    note &= 127u;
    if (t >= len || (vel & MV_SEQ_PT)) return;  /* (an automation point is no note: Kris 16 Dec, it showed as one) */
    if (vel) {
        if (pass) return;                       /* (the second pass only closes) */
        if (open[note] != 0xFFFFu && r->nsp < MV_ROLL_NSP) {   /* the same note again: the last one ends */
            mv_roll_span_t *s = &r->sp[r->nsp++];
            s->a = open[note]; s->b = (uint16_t)(t > open[note] ? t : open[note] + 1u);
            s->note = (uint8_t)note; s->trk = (uint8_t)k;
        }
        open[note] = (uint16_t)t;
    } else if (open[note] != 0xFFFFu) {
        uint32_t b = t + pass * len;
        if (b <= open[note]) b = open[note] + 1u;   /* (a tick long at least) */
        if (r->nsp < MV_ROLL_NSP) {
            mv_roll_span_t *s = &r->sp[r->nsp++];
            s->a = open[note]; s->b = (uint16_t)b; s->note = (uint8_t)note; s->trk = (uint8_t)k;
        }
        open[note] = 0xFFFFu;
    }
}

/* the spans from the tracks' events, if they changed since the last (1: made anew). RAM events are copied through
 * a volatile pointer and kept only if seq.ver is the same after it as before: the ISR may write in between (a key
 * recorded), never half way under it (the ISR runs to the end before the main loop goes on). A factory clip (Kris
 * 7 Nov, 1a: played from flash) is read where it is: flash never changes, only which clip, and that moves ver */
static int roll_snap(mv_roll_t *r, const mv_engine_t *e, const mv_sed_t *ed)
{
    static mv_seq_ev_t ev[MV_SEQ_NEV] MV_POOL;  /* (2 KB: the copy, one track at a time; main loop: in the pool) */
    static uint16_t open[128] MV_POOL;          /* a note-on not yet ended: its tick (0xFFFF none) */
    uint32_t v = e->seq.ver, k, i, pass;
    uint32_t L0 = mv_seq_len(e->seqb, 0), L1 = mv_seq_len(e->seqb, 1);
    if (r->valid && v == r->ver && L0 == r->len[0] && L1 == r->len[1] && (ed ? ed->ver : ~0u) == r->sver) return 0;
    r->nsp = 0;
    for (k = 0; k < 2u; k++) {
        if (ed && ed->part == k) {              /* SEQ EDIT: this track as the edit has it (selected ones marked) */
            for (i = 0; i < ed->nn && r->nsp < MV_ROLL_NSP; i++) {
                mv_roll_span_t *s = &r->sp[r->nsp++];
                s->a = ed->n[i].on; s->b = (uint16_t)(ed->n[i].on + ed->n[i].len); s->note = ed->n[i].note;
                s->trk = (uint8_t)(k | (ed->n[i].fl & MV_SED_SEL ? RL_SEL : 0u));
            }
            continue;
        }
        const volatile mv_seq_ev_t *src = e->seq.t[k].ev;
        const uint8_t *rom = e->seq.t[k].rom;
        uint32_t n = e->seq.t[k].n, len = k ? L1 : L0, now = e->seq.t[k].tick, bytes = e->seq.t[k].rom_bytes;
        if (n > MV_SEQ_NEV) { r->valid = 0; return 0; }   /* (never: the ISR caps it) */
        if (!rom) for (i = 0; i < n; i++) { ev[i].tick = src[i].tick; ev[i].note = src[i].note; ev[i].vel = src[i].vel; }
        if (e->seq.ver != v) { r->valid = 0; return 0; }   /* written meanwhile: the next pass tries again (the
                                                   spans half made: made again then) */
        for (i = 0; i < 128u; i++) open[i] = 0xFFFFu;
        for (pass = 0; pass < 2u; pass++) {
            if (rom) {                          /* (from flash: decoded as the ISR plays it, mv_seq.h FLASH) */
                mv_seq_rd_t rd;
                uint32_t t, nt, vl;
                mv_seq_rd_start(&rd, rom, bytes);
                while (mv_seq_rd_next(&rd, &t, &nt, &vl)) snap_ev(r, open, k, pass, len, t, nt, vl);
            } else
                for (i = 0; i < n; i++) snap_ev(r, open, k, pass, len, ev[i].tick, ev[i].note, ev[i].vel);
        }
        for (i = 0; i < 128u; i++)              /* a key still held while recording: up to the playhead */
            if (open[i] != 0xFFFFu && r->nsp < MV_ROLL_NSP) {
                uint32_t b = now >= open[i] ? now : now + len;
                mv_roll_span_t *s = &r->sp[r->nsp++];
                s->a = open[i]; s->b = (uint16_t)(b > open[i] ? b : open[i] + 1u);
                s->note = (uint8_t)i; s->trk = (uint8_t)k;
            }
    }
    r->ver = v; r->len[0] = (uint16_t)L0; r->len[1] = (uint16_t)L1; r->valid = 1; r->sver = ed ? ed->ver : ~0u;
    return 1;
}

static void roll_view(const mv_ui_t *u, const mv_engine_t *e, rl_view_t *w)
{
    const mv_seq_track_t *T;
    w->trk = mv_ui_track(u, e);
    w->both = e->perf[MV_PF_MODE] != MV_KEY_SINGLE && u->panel == MV_UI_BOTH;
    w->len[0] = mv_seq_len(e->seqb, 0); w->len[1] = mv_seq_len(e->seqb, 1);
    w->nbar = w->len[w->trk] / MV_SEQ_BAR;
    T = &e->seq.t[w->trk];
    w->ed = mv_ui_edit(u) && u->sed && u->sed->on && u->sed->part == w->trk ? u->sed : 0;
    if (w->ed) {                                /* SEQ EDIT: the cursor's bar; the playhead only when it is in it */
        w->bar = (uint32_t)w->ed->pos / MV_SEQ_BAR;
        if (w->bar >= w->nbar) w->bar = 0;
        w->col = -1;
        if (e->seq_live && T->len) {
            uint32_t len = T->len, cur = (T->tick + len - 1u) % len;
            if (cur / MV_SEQ_BAR == w->bar) w->col = (int32_t)((cur % MV_SEQ_BAR) / RL_STEP_TK);
        }
    } else if (e->seq_live && T->len) {                /* running: the bar the track plays, and its column */
        uint32_t len = T->len, cur = (T->tick + len - 1u) % len;   /* (tick: the next to play) */
        w->bar = cur / MV_SEQ_BAR;
        w->col = (int32_t)((cur % MV_SEQ_BAR) / RL_STEP_TK);
        if (w->bar >= w->nbar) w->bar = 0;      /* (LENGTH just shortened) */
    } else {
        w->bar = u->roll_bar < w->nbar ? u->roll_bar : w->nbar - 1u;
        w->col = -1;
    }
    w->lo = u->roll_lo;
}

/* the rows fitted to the notes the page shows (all of the track's, not only this bar's: steady as the bar moves) */
static void roll_fit(mv_roll_t *r, mv_ui_t *u, const rl_view_t *w)
{
    uint32_t i, mn = 127, mx = 0, any = 0;
    int32_t lo;
    for (i = 0; i < r->nsp; i++)
        if (RL_T(&r->sp[i]) == w->trk || w->both) {
            if (r->sp[i].note < mn) mn = r->sp[i].note;
            if (r->sp[i].note > mx) mx = r->sp[i].note;
            any = 1;
        }
    if (!any) lo = 48;                          /* nothing yet: C3 .. A#4 */
    else if (mx - mn >= MV_ROLL_ROWS) lo = (int32_t)mn;   /* wider than the rows: from the lowest */
    else lo = (int32_t)(mn + mx) / 2 - (int32_t)MV_ROLL_ROWS / 2;
    if (lo < 0) lo = 0;
    if (lo > 128 - (int32_t)MV_ROLL_ROWS) lo = 128 - (int32_t)MV_ROLL_ROWS;
    u->roll_lo = (uint8_t)lo;
    u->roll_fit = 0;
}

/* a note's piece in the bar shown, as screen x (it may stretch outside: clipped by the strip) */
static void span_piece(const rl_view_t *w, const mv_roll_span_t *s, uint32_t a, uint32_t b, int32_t xs, uint32_t row,
                       uint16_t c)
{
    uint32_t b0 = (w->bar % (w->len[RL_T(s)] / MV_SEQ_BAR)) * MV_SEQ_BAR;   /* the bar's first tick in its loop */
    int32_t x0, x1, y;
    if (b <= b0 || a >= b0 + MV_SEQ_BAR) return;   /* not in this bar */
    x0 = RL_X0 + (int32_t)(((int32_t)a - (int32_t)b0) * RL_CW / (int32_t)RL_STEP_TK);
    x1 = RL_X0 + (int32_t)(((int32_t)b - (int32_t)b0) * RL_CW / (int32_t)RL_STEP_TK);
    if (x1 - x0 < 2) x1 = x0 + 2;
    if (x0 < RL_X0) x0 = RL_X0;
    if (x1 > RL_X0 + 16 * RL_CW) x1 = RL_X0 + 16 * RL_CW;
    y = (int32_t)row * RL_RH;
    cv_rect(x0 + 1 - xs, y + 1, x1 - x0 - 1, RL_RH - 2, c);   /* (in the strip: xs its left edge on screen) */
}

/* the grid's columns from x (screen) for w px: lanes, lines, notes, the playhead */
static void roll_strip(const mv_roll_t *r, const rl_view_t *w, int32_t x, int32_t wd)
{
    uint32_t i, rw, k;
    cv_begin((uint32_t)wd, (uint32_t)RL_H, RL_C_BG);
    for (rw = 0; rw < MV_ROLL_ROWS; rw++) {     /* the lanes: white keys shaded, a line under each C */
        uint32_t n = w->lo + MV_ROLL_ROWS - 1u - rw;
        int32_t y = (int32_t)rw * RL_RH;
        if (!RL_BLACK[n % 12u]) cv_rect(0, y, wd, RL_RH, RL_C_LANE);
        if (n % 12u == 0u) cv_rect(0, y + RL_RH - 1, wd, 1, RL_C_CROW);
    }
    for (i = 0; i <= 16u; i++) {                /* the 1/16 lines, the beats brighter */
        int32_t gx = RL_X0 + (int32_t)i * RL_CW;
        if (gx >= x && gx < x + wd) cv_rect(gx - x, 0, 1, RL_H, i % 4u ? RL_C_GSTEP : RL_C_GBEAT);
    }
    for (k = 0; k < 2u; k++) {                  /* the other track (BOTH) first, under; then the selected one */
        uint32_t trk = k ? w->trk : w->trk ^ 1u;
        if (!k && !w->both) continue;
        for (i = 0; i < r->nsp; i++) {
            const mv_roll_span_t *s = &r->sp[i];
            uint32_t len = w->len[trk], row;
            uint16_t c = k ? (s->trk & RL_SEL ? RL_C_HEAD : RL_C_UP) : RL_C_LO;   /* (SEQ EDIT: selected ones white) */
            if (RL_T(s) != trk) continue;
            if (s->note < w->lo) row = MV_ROLL_ROWS - 1u;   /* below the rows: a mark on the bottom edge */
            else if (s->note >= w->lo + MV_ROLL_ROWS) row = 0;   /* above: on the top edge */
            else row = w->lo + MV_ROLL_ROWS - 1u - s->note;
            if (s->note < w->lo || s->note >= w->lo + MV_ROLL_ROWS) {
                uint32_t b0 = (w->bar % (len / MV_SEQ_BAR)) * MV_SEQ_BAR, a = s->a, b = s->b > len ? len : s->b;
                if (b > b0 && a < b0 + MV_SEQ_BAR) {
                    int32_t x0 = RL_X0 + (int32_t)(((int32_t)(a > b0 ? a : b0) - (int32_t)b0) * RL_CW / (int32_t)RL_STEP_TK);
                    cv_rect(x0 - x, row ? RL_H - 1 : 0, 4, 1, c);
                }
                continue;
            }
            if (s->b <= len) span_piece(w, s, s->a, s->b, x, row, c);
            else {                              /* held over the loop's end: its two pieces */
                span_piece(w, s, s->a, len, x, row, c);
                span_piece(w, s, 0, s->b - len, x, row, c);
            }
        }
    }
    if (w->ed) {                                /* SEQ EDIT: the cursor's step, framed (top and bottom bars, its edges) */
        const int32_t b0 = (int32_t)((w->bar % w->nbar) * MV_SEQ_BAR), p = (int32_t)w->ed->pos - b0;
        if (p >= 0 && p < (int32_t)MV_SEQ_BAR) {
            int32_t x0 = RL_X0 + p * RL_CW / (int32_t)RL_STEP_TK, x1 = RL_X0 + (p + (int32_t)w->ed->grid) * RL_CW / (int32_t)RL_STEP_TK;
            if (x1 > RL_X0 + 16 * RL_CW) x1 = RL_X0 + 16 * RL_CW;
            if (x1 > x && x0 < x + wd) {
                int32_t a = x0 > x ? x0 : x, b = x1 < x + wd ? x1 : x + wd;
                cv_rect(a - x, 0, b - a, 2, RL_C_KLIT); cv_rect(a - x, RL_H - 2, b - a, 2, RL_C_KLIT);
                if (x0 >= x && x0 < x + wd) cv_rect(x0 - x, 0, 1, RL_H, RL_C_KLIT);
                if (x1 - 1 >= x && x1 - 1 < x + wd) cv_rect(x1 - 1 - x, 0, 1, RL_H, RL_C_KLIT);
            }
        }
    }
    if (w->col >= 0) {                          /* the playhead: a white line mid-column */
        int32_t px = RL_X0 + w->col * RL_CW + 6;
        if (px >= x && px < x + wd) cv_rect(px - x, 0, 1, RL_H, RL_C_HEAD);
    }
    cv_blit((uint32_t)x, (uint32_t)RL_Y0);
}

/* the 1/16 column c (0..15; the last one with the grid's closing line) */
static void roll_col(const mv_roll_t *r, const rl_view_t *w, int32_t c)
{
    roll_strip(r, w, RL_X0 + c * RL_CW, c == 15 ? RL_CW + 1 : RL_CW);
}

/* the key strip: the C names, the keys (lit: sounding) */
static void roll_keys(const rl_view_t *w, uint32_t lit)
{
    uint32_t rw;
    char nb[8];
    cv_begin((uint32_t)RL_X0, (uint32_t)RL_H, RL_C_BG);
    for (rw = 0; rw < MV_ROLL_ROWS; rw++) {
        uint32_t n = w->lo + MV_ROLL_ROWS - 1u - rw, blk = RL_BLACK[n % 12u];
        int32_t y = (int32_t)rw * RL_RH;
        if (n % 12u == 0u) { note_txt(nb, n); cv_text(0, y - 5, &FONT_S, nb, RL_C_CNAME); }   /* (on its row's line) */
        cv_rect(RL_KX, y, blk ? 5 : 8, RL_RH - 1, lit >> rw & 1u ? RL_C_KLIT : blk ? RL_C_KBLK : RL_C_KWHT);
    }
    cv_blit(0, (uint32_t)RL_Y0);
}

/* SEQ EDIT, SEL held: what the keys do (Kris 17 Dec; mvance.c sed_key_cmd), over the rows, in three bands (the
 * canvas: 240 x 64). Keys by place: C .. B the first C's octave; HIGH C / D the top ones; LOW F .. B under it */
static const char *const RL_LEG[18][2] = {
    {"C", "MOVE <"}, {"C#", "VIEW DN"}, {"D", "MOVE >"}, {"D#", "VIEW UP"}, {"E", "SHORTER"}, {"F#", "SEL ALL"},
    {"F", "LONGER"}, {"G#", "SLIDE"}, {"G", "PITCH -"}, {"A#", "UNDO"}, {"A", "PITCH +"}, {"B", "DELETE"},
    {"HIGH C", "OCT -"}, {"HIGH D", "OCT +"}, {"LOW F", "< NOTE"}, {"LOW G", "NOTE >"}, {"LOW A", "VEL -"},
    {"LOW B", "VEL +"}};
static void roll_legend(void)
{
    uint32_t b, i;
    for (b = 0; b < 3u; b++) {
        const uint32_t y0 = b * 62u, h = b < 2u ? 62u : (uint32_t)RL_H - 124u;
        cv_begin(240, h, RL_C_BG);
        cv_oy = -(int32_t)y0;                   /* (drawn in the rows' own y: each band keeps its part) */
        cv_text(4, 1, &FONT_S, "SEL + KEY (FROM THE FIRST C)", RL_C_CNAME);
        for (i = 0; i < 18u; i++) {
            const int32_t x = i & 1u ? 124 : 4, y = 20 + (int32_t)(i / 2u) * 18;
            cv_text(x, y, &FONT_S, RL_LEG[i][0], RL_C_UP);
            cv_text(x + 56, y, &FONT_S, RL_LEG[i][1], RL_C_HEAD);
        }
        cv_oy = 0;
        cv_blit(0, (uint32_t)RL_Y0 + y0);
    }
}

void mv_roll_draw(mv_roll_t *r, mv_ui_t *u, const mv_engine_t *e, int all)
{
    rl_view_t w;
    uint32_t key, rw, lit = 0;
    int32_t c;
    const int leg = mv_ui_legend(u);
    if (all) { r->grid_key = r->keys_key = r->foot_key = ~0u; r->ph = -1; r->legend = 0; }
    if (leg != r->legend) {                     /* the legend on, or off: everything anew */
        r->legend = (uint8_t)leg;
        r->grid_key = r->keys_key = r->foot_key = ~0u; r->ph = -1;
        if (leg) { roll_legend(); RL_FOOT("RELEASE SEL: THE ROLL"); }
    }
    if (leg) return;
    roll_view(u, e, &w);
    (void)roll_snap(r, e, w.ed);
    if ((w.trk | w.both << 1) != r->shown) { r->shown = (uint8_t)(w.trk | w.both << 1); u->roll_fit = 1; }   /* another
                                                   track (PART SELECT): its rows fitted */
    if (u->roll_fit && r->valid) { roll_fit(r, u, &w); w.lo = u->roll_lo; }
    if (w.ed && w.ed->cur >= 0 && w.ed->ver != r->fver) {   /* SEQ EDIT: the rows follow the cursor's note (Kris 17
                                                   Dec), until VIEW moves them (they stay until the cursor moves) */
        const int32_t nt = w.ed->n[w.ed->cur].note, rows = (int32_t)MV_ROLL_ROWS;
        int32_t lo = (int32_t)u->roll_lo;
        r->fver = w.ed->ver;
        if (nt < lo + 2) lo = nt - 2;
        else if (nt > lo + rows - 3) lo = nt - rows + 3;
        if (lo < 0) lo = 0;
        if (lo > 128 - rows) lo = 128 - rows;
        u->roll_lo = (uint8_t)lo; w.lo = (uint32_t)lo;
    }
    /* the grid: anew when the notes, the bar, the rows or the mode moved; else the playhead's two columns */
    key = ((r->ver * 31u + w.bar) * 31u + w.lo) * 31u + (w.trk | w.both << 1) + (w.len[0] << 4) + (w.len[1] << 9);
    if (w.ed) key = (key * 31u + w.ed->ver) * 31u + w.ed->pos + 7u;   /* (SEQ EDIT: its notes, its cursor) */
    if (key != r->grid_key) {
        r->grid_key = key;
        for (c = 0; c < 16; c++) roll_col(r, &w, c);
        r->ph = w.col;
    } else if (w.col != r->ph) {
        int32_t was = r->ph;
        r->ph = w.col;
        if (was >= 0) roll_col(r, &w, was);
        if (w.col >= 0) roll_col(r, &w, w.col);
    }
    for (rw = 0; rw < MV_ROLL_ROWS; rw++)       /* the keys sounding (either part) */
        if (mv_engine_sounding(e, w.lo + MV_ROLL_ROWS - 1u - rw)) lit |= 1u << rw;
    if ((key = lit * 131u + w.lo) != r->keys_key) { r->keys_key = key; roll_keys(&w, lit); }
    if (mv_ui_edit(u)) { edit_foot(r, u, e, &w); return; }
    {   /* the foot line: BAR n/m  ROOT F3  +5  TR L (28 characters at most: 240 px of FONT_S) */
        static const char *const TR[MV_SQX_N] = {"OFF", "L", "U", "L+U"};
        const mv_seq_track_t *T = &e->seq.t[w.trk];
        char s[40], nb[8];
        const char *a;
        uint32_t i = 0, x = e->seqb[MV_SQ_XPOSE] < MV_SQX_N ? e->seqb[MV_SQ_XPOSE] : 0u, root = T->root;
        int32_t off = T->xpose, m;
        const char *gap = w.nbar >= 10u ? " " : "  ";   /* (a loop of 10+ bars: 2 digits more, a space less a gap) */
        for (a = "BAR "; *a; a++) s[i++] = *a;
        if (w.bar + 1u >= 10u) s[i++] = (char)('0' + (w.bar + 1u) / 10u);   /* (1..32 bars, Kris 7 Nov 2a) */
        s[i++] = (char)('0' + (w.bar + 1u) % 10u); s[i++] = '/';
        if (w.nbar >= 10u) s[i++] = (char)('0' + w.nbar / 10u);
        s[i++] = (char)('0' + w.nbar % 10u);
        for (a = gap; *a; a++) s[i++] = *a;
        for (a = "ROOT "; *a; a++) s[i++] = *a;
        if (root == MV_SEQ_NOROOT) s[i++] = '-';
        else { note_txt(nb, root); for (a = nb; *a; a++) s[i++] = *a; }
        for (a = gap; *a; a++) s[i++] = *a;
        s[i++] = off < 0 ? '-' : '+';
        m = off < 0 ? -off : off;
        if (m >= 10) s[i++] = (char)('0' + m / 10);
        s[i++] = (char)('0' + m % 10);
        for (a = gap; *a; a++) s[i++] = *a;
        for (a = "TR "; *a; a++) s[i++] = *a;
        for (a = TR[x]; *a; a++) s[i++] = *a;
        s[i] = 0;                               /* (at most 30, as "BAR 1/8  ROOT C#-1  -24  TR L+U" or "BAR 12/32
                                                   ROOT C#-1 -24 TR L+U": in practice 27) */
        key = 2166136261u;
        for (a = s; *a; a++) key = (key ^ (uint8_t)*a) * 16777619u;
        if (key != r->foot_key) { r->foot_key = key; RL_FOOT(s); }
    }
}
