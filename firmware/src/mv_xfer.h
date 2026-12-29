/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance program transfer (Kris 4 Nov, F1 + F2: fm1-port/mvance-bank-transfer-proposal-2026-11-04.md): JP-8080
 * SysEx over USB, so a computer (docs/bank.html) can send programs into chosen slots, audition one without saving,
 * and read every program back.
 *
 * In (DT1, F0 41 dev 00 06 12 a3 a2 a1 a0 data.. sum F7; any device id):
 *   01 00 aa xx   the TEMPORARY performance: what plays now (not saved: the program shows edited, SAVE keeps it)
 *   03 pp aa xx   PERFORMANCE pp (0..63) = program slot pp+1: written straight into the slot (flash when silent)
 *   02 bb pp xx   USER PATCH bb x 64 + pp/2: patches 1..64 = the UPPER patch of slots 1..64 (the rest ignored)
 *     aa  00        common: name 0..15, KEY MODE 0x10, SPLIT 0x11, BALANCE 0x13 (the JP-8080's); PANEL SELECT 0x12
 *                   LOWER (1) with KEY MODE SINGLE (Kris 28 Nov): the JP plays the lower patch, M-vance's SINGLE
 *                   the upper, so that performance's 42 / 43 that follow are taken as its upper, 40 / 41 its lower
 *         40 / 41   the upper patch (41: its bytes 128..247), 42 / 43 the lower patch
 *         70        M-vance's own: the 16 performance bytes (MV_PF_*: VOICES, CH LO / UP, ARP .. that the JP's
 *                   common has no place for). Not a JP-8080 area: a JP ignores it
 *         72        M-vance's own (Kris 19 Dec 2026, F2: claude/jt80x0-settings-link-proposal-2026-12-19.md): the
 *                   FM-1's settings, not the sound (the bytes: MV_XF_ST_* below). Held in range as the panel holds
 *                   them, heard at once, kept in flash as a panel change is. 01 00 72 only. Firmware from before
 *                   29 Dec 2026 has the first 8 (REVERB, OUT GAIN) and ignores the rest; how many an FM-1 has, the
 *                   length of its answer to the read says
 * Request (RQ1, F0 41 dev 00 06 11 a3 a2 a1 a0 s3 s2 s1 s0 sum F7):
 *   03 pp 00 00 / size 00 nn 00 00   performances pp .. pp+nn-1 (nn 0 or a smaller size: one)
 *   01 00 00 00                      the temporary performance (what plays)
 *   01 00 72 00                      the settings (area 72): one DT1 of MV_XF_SET_N bytes. Not a read of what plays:
 *                                    it neither links nor renews the link
 *   answered with 4 DT1s a performance: common (20 bytes), upper (248, one message), lower (248), 70 (16), device
 *   id 10h; the same messages tools/make_bank.py writes, so a dump is a bank file as it stands.
 *
 * Who is there (Kris 15 Nov, 2a: fm1-port/mvance-library-editor-proposal-2026-11-15.md): the MIDI Universal Device
 * Inquiry F0 7E dev 06 01 F7 (dev 7F, all, or ours, 10h) is answered F0 7E 10 06 02 7D 4D 56 41 4E v1 v2 v3 00 F7:
 * manufacturer 7D (non-commercial), family "MV", member "AN", the firmware's version (APP_VER "a.b.c": a b c).
 * The patch library page (docs/library.html) asks first, and writes only to a device that answers M-vance.
 *
 * No flow control (DT1 has none): USB holds one received message at a time, so a sender waits ~30 ms between them
 * (docs/bank.html does). Main loop only. */
#pragma once
#include <stdint.h>
#include "mv_prog.h"
#include "mv_voice.h"

#define MV_XF_AREA_EXT 0x70u                    /* 03 pp 70 00: the 16 performance bytes (M-vance's own area) */
#define MV_XF_AREA_SET 0x72u                    /* 01 00 72 00: the settings (M-vance's own area, Kris 19 Dec 2026) */
/* its bytes (Kris 29 Dec 2026: claude/fm1-plugins-settings-link-proposal-2026-12-29.md; only ever added to at the end).
 * Not here, on purpose: MIDI CH, CH MODE, NOTE IN, CLK IN, LOCAL (written from outside they would cut the notes or the
 * clock), and what is this one FM-1's own (KEYS, VOICES, the screen) */
enum { MV_XF_ST_RV = 0,                         /* 00..06 REVERB (MV_RV_* order) */
       MV_XF_ST_OUTG = MV_RV_N,                 /* 07 OUT GAIN (MV_OUTG_*) */
       MV_XF_ST_ARP,                            /* 08..10 ARP (MV_ARP_* order: ON first) */
       MV_XF_ST_ASYNC = MV_XF_ST_ARP + MV_ARP_N,   /* 11 ARP SYNC */
       MV_XF_ST_PVELO,                          /* 12 PATCH VELO */
       MV_XF_ST_TEMPO,                          /* 13, 14 TEMPO: its high bits (>> 7), its low 7 (a SysEx byte ends at 127) */
       MV_XF_ST_CK = MV_XF_ST_TEMPO + 2,        /* 15..18 CLICK (MV_CK_* order) */
       MV_XF_SET_N = MV_XF_ST_CK + MV_CK_N };
_Static_assert(MV_XF_ST_OUTG == 0x07 && MV_XF_ST_ARP == 0x08 && MV_XF_ST_ASYNC == 0x11 && MV_XF_ST_PVELO == 0x12 &&
               MV_XF_ST_TEMPO == 0x13 && MV_XF_ST_CK == 0x15 && MV_XF_SET_N == 0x19, "area 72's bytes stay where they are");
#define MV_XF_TEMPO_MIN 40u                     /* (as mv_ui.c TEMPO_MIN / MAX) */
#define MV_XF_TEMPO_MAX 240u
#define MV_XF_DEV 0x10u                         /* the device id a dump goes out with (the JP's default, 17) */
#define MV_XF_MSG_MAX (12u + 248u)              /* the longest message: a whole patch */

/* what a received message did (bits) */
enum { MV_XF_NONE = 0, MV_XF_SLOT = 1, MV_XF_TEMP = 2, MV_XF_REQ = 4, MV_XF_BAD = 8,
       MV_XF_SET = 16 };                         /* (16: the settings written, area 72) */

typedef struct {
    uint16_t rx_n, tx_n;                        /* messages taken / sent in this transfer (the screen counts them) */
    uint8_t last_slot;                          /* the slot the last message wrote (0..63; 0xFF: none yet) */
    uint8_t dump_pp, dump_n, dump_k, dump_temp; /* a dump to send: performance dump_pp on, dump_n left, its message
                                                   dump_k (0 common, 1 upper, 2 lower, 3 own bytes); temp: what plays */
    uint8_t lo_up;                              /* (Kris 28 Nov) the performance whose last common said SINGLE with
                                                   PANEL SELECT LOWER: its patches come in swapped (1..64 slot + 1,
                                                   MV_XF_TGT_TEMP what plays; 0 none) */
    uint8_t dump_set;                           /* the dump asked for is the settings (area 72): one message */
} mv_xfer_t;
#define MV_XF_TGT_TEMP 0x41u                    /* lo_up: the temporary performance */

#define MV_XF_IDENT_LEN 15u                     /* the identity reply: F0 .. F7 */
/* the Universal Device Inquiry (body: 7E dev 06 01) -> the identity reply in out (at least MV_XF_IDENT_LEN), its
 * length; 0 when body is not the inquiry, or for another device id. ver: APP_VER ("1.2", "0.9.3"; digits else 0) */
uint32_t mv_xfer_ident(const uint8_t *body, uint32_t n, const char *ver, uint8_t *out, uint32_t cap);

/* a received SysEx (body: the bytes between F0 and F7) checked as a JP-8080 message to us: its command (0x11 RQ1,
 * 0x12 DT1, or another), 0 not a JP-8080 message, -1 one with a bad byte or sum. Shared with mv_seqx.c */
int mv_xfer_check(const uint8_t *body, uint32_t n);
/* a DT1 of len bytes (each sent & 7F) to addr (a3 a2 a1 a0, a byte each) into out (len + 12 bytes): its length */
uint32_t mv_xfer_dt1(uint8_t *out, uint32_t addr, const uint8_t *d, uint32_t len);

/* the settings as area 72 has them (MV_XF_SET_N bytes, MV_XF_ST_*) */
void mv_xfer_settings(const mv_engine_t *e, uint8_t *out);
/* one received SysEx (body: the bytes between F0 and F7). A slot written goes through mv_prog_write (marked, to
 * flash when the caller flushes); the temporary area writes the engine's sound. Returns MV_XF_* bits */
uint32_t mv_xfer_rx(mv_xfer_t *x, mv_prog_t *g, mv_engine_t *e, const uint8_t *body, uint32_t n);
/* the next message of a requested dump into out (F0 .. F7, at most MV_XF_MSG_MAX): its length, 0 when none is due */
uint32_t mv_xfer_next(mv_xfer_t *x, const mv_prog_t *g, const mv_engine_t *e, uint8_t *out, uint32_t cap);
