/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance program transfer: implementation (addresses and protocol in mv_xfer.h). */
#include "mv_xfer.h"

#define A_TEMP 0x01u                            /* address byte a3: the temporary performance */
#define A_USER 0x02u                            /* user patches */
#define A_PERF 0x03u                            /* user performances */

static uint8_t xf_sum(const uint8_t *a, uint32_t n)   /* Roland: address + data + sum = 0 (mod 128) */
{
    uint32_t s = 0, i;
    for (i = 0; i < n; i++) s += a[i];
    return (uint8_t)((128u - (s & 0x7Fu)) & 0x7Fu);
}

/* a DT1 of len bytes to addr: F0 41 10 00 06 12 a3 a2 a1 a0 data sum F7; its length */
static uint32_t xf_dt1(uint8_t *out, uint32_t addr, const uint8_t *d, uint32_t len)
{
    uint32_t i, n = 0;
    out[n++] = 0xF0u; out[n++] = 0x41u; out[n++] = MV_XF_DEV; out[n++] = 0x00u; out[n++] = 0x06u; out[n++] = 0x12u;
    out[n++] = (uint8_t)(addr >> 24); out[n++] = (uint8_t)(addr >> 16); out[n++] = (uint8_t)(addr >> 8); out[n++] = (uint8_t)addr;
    for (i = 0; i < len; i++) out[n++] = d[i] & 0x7Fu;
    out[n] = xf_sum(out + 6, n - 6u); n++;
    out[n++] = 0xF7u;
    return n;
}

uint32_t mv_xfer_dt1(uint8_t *out, uint32_t addr, const uint8_t *d, uint32_t len) { return xf_dt1(out, addr, d, len); }

void mv_xfer_settings(const mv_engine_t *e, uint8_t *out)
{
    uint32_t k;
    const uint32_t bpm = e->tempo;
    for (k = 0; k < MV_RV_N; k++) out[MV_XF_ST_RV + k] = e->rvb[k];
    out[MV_XF_ST_OUTG] = e->outg;
    for (k = 0; k < MV_ARP_N; k++) out[MV_XF_ST_ARP + k] = e->arpb[k];
    out[MV_XF_ST_ASYNC] = e->arpsync;
    out[MV_XF_ST_PVELO] = e->pvelo;
    out[MV_XF_ST_TEMPO] = (uint8_t)(bpm >> 7); out[MV_XF_ST_TEMPO + 1] = (uint8_t)(bpm & 0x7Fu);
    for (k = 0; k < MV_CK_N; k++) out[MV_XF_ST_CK + k] = e->ckb[k];
}

static uint8_t xf_held(uint32_t v, uint32_t lo, uint32_t hi) { return (uint8_t)(v < lo ? lo : v > hi ? hi : v); }

/* bytes written to area 72 from off on, into the engine, each in range as the panel has it; bytes past the last ignored */
static void xf_settings_write(mv_engine_t *e, uint32_t off, const uint8_t *d, uint32_t len)
{
    uint32_t i, bpm = e->tempo;
    for (i = 0; i < len && off + i < MV_XF_SET_N; i++) {
        const uint32_t k = off + i, v = d[i];
        if (k < MV_XF_ST_OUTG) e->rvb[k - MV_XF_ST_RV] = xf_held(v, 0, k - MV_XF_ST_RV == MV_RV_FREEZE ? 1u : 127u);
        else if (k == MV_XF_ST_OUTG) e->outg = xf_held(v, 0, MV_OUTG_N - 1u);
        else if (k < MV_XF_ST_ASYNC) e->arpb[k - MV_XF_ST_ARP] = xf_held(v, MV_ARP_MIN[k - MV_XF_ST_ARP], MV_ARP_MAX[k - MV_XF_ST_ARP]);
        else if (k == MV_XF_ST_ASYNC) e->arpsync = xf_held(v, 0, 1u);
        else if (k == MV_XF_ST_PVELO) e->pvelo = xf_held(v, 0, 1u);
        else if (k == MV_XF_ST_TEMPO) bpm = v << 7 | (bpm & 0x7Fu);
        else if (k == MV_XF_ST_TEMPO + 1u) bpm = (bpm & ~0x7Fu) | v;
        else e->ckb[k - MV_XF_ST_CK] = xf_held(v, MV_CK_MIN[k - MV_XF_ST_CK], MV_CK_MAX[k - MV_XF_ST_CK]);
    }
    if (off <= MV_XF_ST_TEMPO + 1u && off + len > MV_XF_ST_TEMPO)   /* (in range once both its bytes are in) */
        e->tempo = xf_held(bpm, MV_XF_TEMPO_MIN, MV_XF_TEMPO_MAX);
}

int mv_xfer_check(const uint8_t *body, uint32_t n)
{
    uint32_t i;
    if (n < 11u || body[0] != 0x41u || body[2] != 0x00u || body[3] != 0x06u) return 0;   /* not a JP-8080 */
    for (i = 1; i < n; i++) if (body[i] > 0x7Fu) return -1;
    if (xf_sum(body + 5, n - 6u) != body[n - 1u]) return -1;   /* address + data (+ size) against the sum */
    return body[4];
}

/* one area's bytes into a performance (its two patches and its performance bytes), checked first: 1 taken */
static int xf_apply(mv_patch_t *up, mv_patch_t *lo, uint8_t *pf, uint32_t area, uint32_t off, const uint8_t *d,
                    uint32_t len, const uint8_t *body, uint32_t n)
{
    uint32_t i;
    if (area == 0x00u) {                        /* common: the name, KEY MODE, SPLIT, BALANCE (the rest: the JP's) */
        for (i = 0; i < len; i++) {
            uint32_t a = off + i, v = d[i];
            if (a < 16u) up->b[a] = (uint8_t)(v < 32u || v > 125u ? 32u : v);   /* (a name: ASCII 32..125) */
            else if (a == 0x10u) pf[MV_PF_MODE] = (uint8_t)(v > MV_KEY_SPLIT ? MV_KEY_SINGLE : v);
            else if (a == 0x11u) pf[MV_PF_SPLIT] = (uint8_t)v;
            else if (a == 0x13u) pf[MV_PF_BAL] = (uint8_t)v;
        }
        return 1;
    }
    if (area == MV_XF_AREA_EXT) {               /* M-vance's own: all 16, held in range as a whole */
        uint8_t t[MV_PROG_PERF];
        if (off + len > MV_PROG_PERF) return 0;
        for (i = 0; i < MV_PROG_PERF; i++) t[i] = pf[i];
        for (i = 0; i < len; i++) t[off + i] = d[i];
        if (!mv_prog_perf_ok(t)) return 0;
        for (i = 0; i < MV_PROG_PERF; i++) pf[i] = t[i];
        return 1;
    }
    if (area >= 0x40u && area <= 0x43u) {       /* a patch: the parser's own checks, as the temporary area */
        static uint8_t m[MV_SYSEX_MAX + 4u];
        mv_patch_t t = area < 0x42u ? *up : *lo;
        int32_t no;
        if (n + 2u > sizeof m) return 0;
        m[0] = 0xF0u;
        for (i = 0; i < n; i++) m[1u + i] = body[i];
        m[n + 1u] = 0xF7u;
        m[6] = 0x01u; m[7] = 0x00u; m[8] = (uint8_t)(0x40u | (area & 1u));   /* 01 00 40/41 xx */
        m[n] = xf_sum(m + 6, n - 6u);           /* (the address changed: so does the sum; the original was checked) */
        if (mv_sysex_parse(m, n + 2u, &t, &no) != MV_SX_OK) return 0;
        if (area < 0x42u) *up = t; else *lo = t;
        return 1;
    }
    return 0;                                   /* (08, 10, 11 ..: the JP's parts we do not have) */
}

/* (Kris 28 Nov) a JP performance in SINGLE plays the part PANEL SELECT (common 0x12) names; M-vance's SINGLE plays
 * its upper. A common holding 0x12 marks its target tgt (slot + 1, or MV_XF_TGT_TEMP) when it says SINGLE + LOWER,
 * and clears the mark otherwise (a new performance); its patches then come in swapped. tgt 0: never (user patches) */
static void xf_panel(mv_xfer_t *x, uint32_t tgt, uint32_t area, uint32_t off, const uint8_t *d, uint32_t len,
                     const uint8_t *pf)
{
    if (!tgt || area != 0x00u || off > 0x12u || off + len <= 0x12u) return;
    x->lo_up = (uint8_t)(pf[MV_PF_MODE] == MV_KEY_SINGLE && d[0x12u - off] == 1u ? tgt : 0u);
}

static uint32_t xf_area(const mv_xfer_t *x, uint32_t tgt, uint32_t area)   /* a patch's area, swapped when marked */
{
    return tgt && x->lo_up == tgt && area >= 0x40u && area <= 0x43u ? area ^ 0x02u : area;
}

uint32_t mv_xfer_ident(const uint8_t *body, uint32_t n, const char *ver, uint8_t *out, uint32_t cap)
{
    uint32_t i, k = 0, v = 0;
    uint8_t num[3] = {0, 0, 0};                 /* the version's numbers: "a.b.c" (a missing one: 0) */
    if (n != 4u || body[0] != 0x7Eu || body[2] != 0x06u || body[3] != 0x01u || cap < MV_XF_IDENT_LEN) return 0;
    if (body[1] != 0x7Fu && body[1] != MV_XF_DEV) return 0;   /* (all devices, or ours) */
    for (i = 0; ver && ver[i] && k < 3u; i++) {
        if (ver[i] >= '0' && ver[i] <= '9') { v = v * 10u + (uint32_t)(ver[i] - '0'); if (v > 127u) v = 127u; }
        else if (ver[i] == '.') { num[k++] = (uint8_t)v; v = 0; }
        else break;                             /* ("0.9-dev": the numbers before) */
    }
    if (k < 3u) num[k] = (uint8_t)v;
    out[0] = 0xF0u; out[1] = 0x7Eu; out[2] = MV_XF_DEV; out[3] = 0x06u; out[4] = 0x02u;   /* identity reply */
    out[5] = 0x7Du;                             /* manufacturer: non-commercial */
    out[6] = 'M'; out[7] = 'V';                 /* family */
    out[8] = 'A'; out[9] = 'N';                 /* member: M-vance */
    out[10] = num[0]; out[11] = num[1]; out[12] = num[2]; out[13] = 0x00u;
    out[14] = 0xF7u;
    return MV_XF_IDENT_LEN;
}

uint32_t mv_xfer_rx(mv_xfer_t *x, mv_prog_t *g, mv_engine_t *e, const uint8_t *body, uint32_t n)
{
    /* body: 41 dev 00 06 cmd a3 a2 a1 a0 [data..] sum */
    const uint8_t *a = body + 5;
    uint32_t i, len;
    int cmd = mv_xfer_check(body, n);
    if (!cmd) return MV_XF_NONE;                /* not a JP-8080 */
    if (cmd < 0) return MV_XF_BAD;
    if (body[4] == 0x11u) {                     /* RQ1: a dump to send (one at a time: a new one replaces it) */
        if (n != 14u) return MV_XF_BAD;
        x->dump_set = 0;
        if (a[0] == A_TEMP && a[1] == 0x00u && a[2] == MV_XF_AREA_SET) {   /* the settings: one DT1 (no link) */
            x->dump_pp = 0; x->dump_n = 1; x->dump_temp = 0; x->dump_set = 1;
        } else if (a[0] == A_PERF && a[1] < MV_NPROG) {
            uint32_t nn = body[10] ? body[10] : 1u;   /* the size's pp digit: how many performances */
            if (a[1] + nn > MV_NPROG) nn = MV_NPROG - a[1];
            x->dump_pp = a[1]; x->dump_n = (uint8_t)nn; x->dump_temp = 0;
        } else if (a[0] == A_TEMP && a[1] == 0x00u) {
            x->dump_pp = 0; x->dump_n = 1; x->dump_temp = 1;
        } else
            return MV_XF_NONE;
        x->dump_k = 0; x->tx_n = 0;
        return MV_XF_REQ;
    }
    if (body[4] != 0x12u) return MV_XF_NONE;    /* DT1 only from here */
    len = n - 10u;                              /* 41 dev 00 06 12 + 4 address .. data .. sum */
    if (a[0] == A_TEMP && a[1] == 0x00u && a[2] == MV_XF_AREA_SET) {   /* the settings */
        xf_settings_write(e, a[3], body + 9, len);
        x->rx_n++;
        return MV_XF_SET;
    }
    if (a[0] == A_TEMP && a[1] == 0x00u) {      /* what plays: the engine's own copies */
        mv_patch_t up = e->patch, lo = e->lower;
        uint8_t pf[MV_PROG_PERF];
        for (i = 0; i < MV_PROG_PERF; i++) pf[i] = e->perf[i];
        if (!xf_apply(&up, &lo, pf, xf_area(x, MV_XF_TGT_TEMP, a[2]), a[3], body + 9, len, body, n)) return MV_XF_BAD;
        xf_panel(x, MV_XF_TGT_TEMP, a[2], a[3], body + 9, len, pf);
        e->patch = up; e->lower = lo;
        for (i = 0; i < MV_PROG_PERF; i++) e->perf[i] = pf[i];
        x->rx_n++;
        return MV_XF_TEMP;
    }
    if ((a[0] == A_PERF && a[1] < MV_NPROG) ||
        (a[0] == A_USER && a[1] == 0u && a[2] < 2u * MV_NPROG)) {   /* a slot (user patches 1..64: its upper) */
        uint32_t slot = a[0] == A_PERF ? a[1] : a[2] >> 1;
        uint32_t tgt = a[0] == A_PERF ? slot + 1u : 0u;   /* (user patches: never swapped) */
        uint32_t area = a[0] == A_PERF ? a[2] : 0x40u | (a[2] & 1u);
        mv_patch_t up = *mv_prog_get(g, slot), lo = *mv_prog_lower(g, slot);
        uint8_t pf[MV_PROG_PERF];
        const uint8_t *q = mv_prog_perf(g, slot);
        for (i = 0; i < MV_PROG_PERF; i++) pf[i] = q[i];
        if (!xf_apply(&up, &lo, pf, xf_area(x, tgt, area), a[3], body + 9, len, body, n)) return MV_XF_BAD;
        xf_panel(x, tgt, area, a[3], body + 9, len, pf);
        mv_prog_write(g, slot, &up, &lo, pf);
        x->rx_n++;
        x->last_slot = (uint8_t)slot;
        return MV_XF_SLOT;
    }
    return MV_XF_NONE;
}

uint32_t mv_xfer_next(mv_xfer_t *x, const mv_prog_t *g, const mv_engine_t *e, uint8_t *out, uint32_t cap)
{
    const mv_patch_t *up, *lo;
    uint8_t pf[MV_PROG_PERF], com[20];
    uint32_t base, i, len;
    if (!x->dump_n || cap < MV_XF_MSG_MAX) return 0;
    if (x->dump_set) {                          /* the settings (area 72): one message */
        uint8_t st[MV_XF_SET_N];
        mv_xfer_settings(e, st);
        x->dump_set = 0; x->dump_n = 0; x->tx_n++;
        return xf_dt1(out, (uint32_t)A_TEMP << 24 | (uint32_t)MV_XF_AREA_SET << 8, st, MV_XF_SET_N);
    }
    if (x->dump_temp) {
        up = &e->patch; lo = &e->lower; base = (uint32_t)A_TEMP << 24;
        for (i = 0; i < MV_PROG_PERF; i++) pf[i] = e->perf[i];
    } else {
        const uint8_t *q = mv_prog_perf(g, x->dump_pp);
        up = mv_prog_get(g, x->dump_pp); lo = mv_prog_lower(g, x->dump_pp);
        base = (uint32_t)A_PERF << 24 | (uint32_t)x->dump_pp << 16;
        for (i = 0; i < MV_PROG_PERF; i++) pf[i] = q[i];
    }
    switch (x->dump_k) {
    case 0:                                     /* common: the name, KEY MODE, SPLIT, PANEL SELECT (UPPER), BALANCE */
        for (i = 0; i < 16u; i++) com[i] = up->b[i];
        com[16] = pf[MV_PF_MODE]; com[17] = pf[MV_PF_SPLIT]; com[18] = 0; com[19] = pf[MV_PF_BAL];
        len = xf_dt1(out, base, com, 20u);
        break;
    case 1: len = xf_dt1(out, base | 0x4000u, up->b, MV_PATCH_BYTES); break;
    case 2: len = xf_dt1(out, base | 0x4200u, lo->b, MV_PATCH_BYTES); break;
    default: len = xf_dt1(out, base | (uint32_t)MV_XF_AREA_EXT << 8, pf, MV_PROG_PERF); break;
    }
    if (++x->dump_k == 4u) { x->dump_k = 0; x->dump_pp++; x->dump_n--; }
    x->tx_n++;
    return len;
}
