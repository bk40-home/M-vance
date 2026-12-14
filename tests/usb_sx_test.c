/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Kris (bk40-home) */
/* The received-SysEx ring of firmware/src/usb.c (FELUCCA_SX_FRAMES; Kris 13 Dec 2026,
 * jt80x0-bank-send-drops-proposal-2026-12-13.md, option 2), fed USB-MIDI event packets as EP1 OUT gives them:
 *   - a program's 4 DT1s (20, 248, 248, 16 bytes) arriving while the main loop is busy are all held, in order, whole;
 *   - a fifth while four are held is dropped, the four kept; once one is taken, the next is held again;
 *   - another status inside a SysEx ends it (not held); the updater's own command (F0 22 24 35 7F F7) is not a frame;
 *   - with FELUCCA_SX_FRAMES 1 (the update loader's build) the old rule: a second while one is held is dropped.
 *   cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-int-to-pointer-cast tests/usb_sx_test.c
 *   (-DFELUCCA_SX_FRAMES=1u: the loader's) */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define HALF_FRAMES 256u
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#define FELUCCA_OTA 1
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1
#ifndef FELUCCA_SX_FRAMES
#define FELUCCA_SX_FRAMES 4u                    /* the app's (platform.c) */
#endif
static void fm1_delay_ms(uint32_t ms) { (void)ms; }
static uint32_t ota_now_ms(void) { return 0; }
static void ota_idle(void) {}
#include "../firmware/src/usb.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* one F0..F7 message as USB-MIDI SysEx packets (CIN 4 continues, 5 / 6 / 7 end), into the receive path */
static void feed(const uint8_t *m, uint32_t n)
{
    uint32_t i = 0;
    while (i < n) {
        const uint32_t k = n - i >= 3u ? 3u : n - i;
        const uint32_t cin = k == 3u && i + 3u < n ? 4u : k == 3u ? 7u : 4u + k;
        uint32_t pkt = cin | (uint32_t)m[i] << 8;
        if (k > 1u) pkt |= (uint32_t)m[i + 1] << 16;
        if (k > 2u) pkt |= (uint32_t)m[i + 2] << 24;
        midi_in_event(pkt);
        i += k;
    }
}
/* a JP-8080 DT1 of len data bytes, each byte tagged (tag, i): its length */
static uint32_t dt1(uint8_t *m, uint8_t tag, uint32_t len)
{
    uint32_t n = 0, i;
    m[n++] = 0xF0; m[n++] = 0x41; m[n++] = 0x10; m[n++] = 0x00; m[n++] = 0x06; m[n++] = 0x12;
    m[n++] = 0x03; m[n++] = 0x05; m[n++] = tag; m[n++] = 0x00;
    for (i = 0; i < len; i++) m[n++] = (uint8_t)((tag + i) & 0x7Fu);
    m[n++] = 0x00;                              /* (the sum: not checked here) */
    m[n++] = 0xF7;
    return n;
}
/* the oldest held frame is a's body (between F0 and F7); taken */
static int take_is(const uint8_t *a, uint32_t an)
{
    const uint8_t *p;
    uint32_t n;
    int ok;
    if (!ota_frame_get(&p, &n)) return 0;
    ok = n == an - 2u && !memcmp(p, a + 1, n);
    ota_frame_done();
    return ok;
}

int main(void)
{
    static uint8_t m[4][300], x[300];
    static const uint32_t LEN[4] = {20u, 248u, 248u, 16u};
    static const uint8_t TAG[4] = {0x00, 0x40, 0x42, 0x70};
    const uint8_t *p;
    uint32_t mn[4], k, n;
#if FELUCCA_SX_FRAMES >= 4u
    uint32_t round, xn;
#endif
    usb.config = 1;
    for (k = 0; k < 4u; k++) mn[k] = dt1(m[k], TAG[k], LEN[k]);
#if FELUCCA_SX_FRAMES >= 4u
    xn = dt1(x, 0x11, 5u);
#else
    (void)x;
#endif

    CHECK(!ota_frame_get(&p, &n), "nothing held at first");
#if FELUCCA_SX_FRAMES >= 4u
    for (round = 0; round < 3u; round++) {     /* (three rounds: the counters go round the ring) */
        for (k = 0; k < 4u; k++) feed(m[k], mn[k]);   /* a program's 4 while the main loop draws */
        feed(x, xn);                            /* a fifth: no room */
        for (k = 0; k < 4u; k++) CHECK(take_is(m[k], mn[k]), "round %u: message %u held whole, in order", round, k);
        CHECK(!ota_frame_get(&p, &n), "round %u: the fifth was dropped", round);
    }
    feed(m[0], mn[0]); feed(m[1], mn[1]);
    CHECK(take_is(m[0], mn[0]), "one taken");
    feed(m[2], mn[2]);                          /* room again */
    CHECK(take_is(m[1], mn[1]) && take_is(m[2], mn[2]), "then the next held");
#else
    feed(m[0], mn[0]); feed(m[1], mn[1]);
    CHECK(take_is(m[0], mn[0]) && !ota_frame_get(&p, &n), "one frame: the second dropped (the loader's rule)");
#endif
    {   /* a note-on inside a SysEx ends it: nothing held; then a whole one is */
        static const uint8_t cut[6] = {0xF0, 0x41, 0x10, 0x00, 0x06, 0x12};
        feed(cut, sizeof cut);
        midi_in_event(0x09u | 0x90u << 8 | 60u << 16 | 100u << 24);
        midi_in_event(0x05u | 0xF7u << 8);       /* (a lone F7 after it) */
        CHECK(!ota_frame_get(&p, &n), "a cut SysEx is not held");
        feed(m[3], mn[3]);
        CHECK(take_is(m[3], mn[3]), "the next whole one is");
    }
    {   /* the updater's command: a request, not a frame */
        static const uint8_t up[6] = {0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7};
        feed(up, sizeof up);
        CHECK(usb.ota_req == 1u && !ota_frame_get(&p, &n), "F0 22 24 35 7F F7: the update request");
    }
    printf("usb_sx_test (%u frames): %s\n", (unsigned)FELUCCA_SX_FRAMES, fails ? "FAILED" : "ok");
    return fails != 0;
}
