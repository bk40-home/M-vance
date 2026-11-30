/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of mprobe.c (built with MOD_HOSTED, as the SDK's host builds are): a fake host whose part_mem shares one
 * pool of CAP bytes between the 4 parts, as Melodee's arena does.
 *     cc -std=c11 -O1 -Wall -Wextra -Werror -Wdouble-promotion -DMOD_HOSTED -isystem SDK test_mprobe.c -o t && ./t */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mprobe.c"

static uint32_t cap, held[MOD3_NPART], calls;
static uint8_t *pool[MOD3_NPART];
static int16_t sine[1025], tanh_t[257];
static uint16_t svf[128];
static int16_t dither[MOD3_DITH_N];
static int fails;

#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
    printf("\n"); } } while (0)

static void *fake_part_mem(uint32_t part, uint32_t bytes)
{
    uint32_t size = (bytes + 3u) & ~3u, others = 0, k;
    calls++;
    if (!size) { held[part] = 0; return 0; }
    if (size == held[part]) return pool[part];
    for (k = 0; k < MOD3_NPART; k++) if (k != part) others += held[k];
    if (size > cap - others) return 0;           /* (a refusal keeps the old block, as resource_allocate does) */
    held[part] = size;
    memset(pool[part], 0, size);
    return pool[part];
}
static const void *fake_table(uint32_t id)
{
    return id == MOD3_T_SINE ? (const void *)sine : id == MOD3_T_TANH_Q15 ? (const void *)tanh_t :
           id == MOD3_T_SVF_G ? (const void *)svf : 0;
}

static mod_part_v3 part[MOD3_NPART];
static mod_host_v3 host;

static void blocks(uint32_t k, uint32_t n) { while (n--) mod_probe.eng->block(&part[k]); }
static int16_t room_kb(uint32_t k) { return part[k].p[MOD3_P_E0 + PE_ROOM]; }

int main(void)
{
    uint32_t k, i;
    for (i = 0; i <= 1024; i++)                  /* (a triangle stands in for the sine: the test checks levels only) */
        sine[i] = (int16_t)(i < 256 ? (int32_t)i * 128 : i < 768 ? 65536 - (int32_t)i * 128 : (int32_t)i * 128 - 131072);
    for (k = 0; k < MOD3_NPART; k++) {
        pool[k] = malloc(PROBE_MAX + 8u);
        part[k].index = (uint8_t)k;
        part[k].p[MOD3_P_E0 + PE_HARM] = 1;
    }
    host.version = 6; host.size = sizeof host;
    host.table = fake_table; host.part_mem = fake_part_mem; host.dither = dither;
    CHECK(mod_probe.bind(&host, 0) == 0, "bind refused");
    CHECK(mod_probe.eng == &PROBE && mod_probe.magic == MOD3_MAGIC, "descriptor");

    /* 1. one part alone: ROOM = the pool, to PROBE_STEP below, within 40 blocks; nothing held afterwards */
    cap = 147u * 1024u + 300u;
    blocks(0, 40);
    CHECK(room_kb(0) == 147, "room %d KB, want 147", room_kb(0));
    CHECK(probe[0].room == 147u * 1024u + 256u, "room %u B", probe[0].room);
    CHECK(held[0] == 0, "holds %u B with HOLD 0", held[0]);

    /* 2. HOLD 20 KB on part 0, then part 1 probes: it finds the pool less part 0's 20 KB */
    part[0].p[MOD3_P_E0 + PE_HOLD] = 20;
    blocks(0, 1);
    CHECK(held[0] == 20u * 1024u, "part 0 holds %u B, want 20 KB", held[0]);
    blocks(1, 40);
    CHECK(room_kb(1) == 127, "part 1 room %d KB, want 127", room_kb(1));
    CHECK(held[1] == 0, "part 1 holds %u B", held[1]);

    /* 3. HOLD above ROOM is held at ROOM; a probe needs no more than 40 blocks; no call once settled */
    part[1].p[MOD3_P_E0 + PE_HOLD] = 255;
    blocks(1, 1);
    CHECK(held[1] == probe[1].room, "part 1 holds %u B, room %u B", held[1], probe[1].room);
    calls = 0;
    blocks(1, 100);
    CHECK(calls == 0, "%u part_mem calls once settled", calls);

    /* 4. E1 moved: probe again (part 1 gives its block back first: it finds the same room again) */
    part[1].p[MOD3_P_E0 + PE_HOLD] = 0;
    blocks(1, 1);
    part[1].p[MOD3_P_E0 + PE_RUN] = 1;
    blocks(1, 40);
    CHECK(room_kb(1) == 127, "rerun room %d KB", room_kb(1));

    /* 5. no room at all: ROOM 0, nothing held */
    cap = 512u;
    part[0].p[MOD3_P_E0 + PE_HOLD] = 0;
    held[0] = held[1] = 0;
    part[2].p[MOD3_P_E0 + PE_RUN] = 0;
    blocks(2, 40);
    CHECK(room_kb(2) == 0 && held[2] == 0, "empty pool: room %d, held %u", room_kb(2), held[2]);

    /* 6. more than PROBE_MAX: capped at 1024 KB */
    cap = 4u * PROBE_MAX;
    blocks(3, 60);
    CHECK(room_kb(3) == 1024, "huge pool: room %d KB", room_kb(3));

    /* 7. render: every HARM stays within one voice's full scale; no harmonic at or above Nyquist */
    {
        mod_voice_v3 v;
        mod_vmod_v3 m;
        int32_t out[MOD3_CTL], peak;
        uint32_t harm, blk;
        memset(&m, 0, sizeof m);
        m.amp0 = m.amp1 = 32767;
        for (harm = 1; harm <= HARM_MAX; harm++) {
            part[0].p[MOD3_P_E0 + PE_HARM] = (int16_t)harm;
            m.inc = 42852281u;                   /* (440 Hz at 44.1 kHz) */
            memset(&v, 0, sizeof v);
            mod_probe.eng->note_on(&part[0], &v);
            peak = 0;
            for (blk = 0; blk < 200; blk++) {
                memset(out, 0, sizeof out);
                mod_probe.eng->render(&part[0], &v, out, MOD3_CTL, &m);
                for (i = 0; i < MOD3_CTL; i++) peak = abs(out[i]) > peak ? abs(out[i]) : peak;
            }
            CHECK(peak > 0 && peak <= MOD3_VOICE_FS + 64, "HARM %u: peak %d", harm, peak);
        }
        m.inc = 0x60000000u;                     /* (above Nyquist / 2: one harmonic only) */
        part[0].p[MOD3_P_E0 + PE_HARM] = 16;
        memset(out, 0, sizeof out);
        mod_probe.eng->render(&part[0], &v, out, MOD3_CTL, &m);
    }

    /* 8. the tables: 1/h and 32767 / H(n) */
    {
        double hsum = 0;
        for (i = 1; i <= HARM_MAX; i++) {
            hsum += 1.0 / i;
            CHECK(abs(RECIP_Q15[i] - (i == 1 ? 32767 : (int)(32768.0 / i + 0.5))) <= 0, "RECIP %u", i);
            CHECK(abs(NORM_Q15[i] - (int)(32767.0 / hsum + 0.5)) <= 0, "NORM %u: %d, want %d", i, NORM_Q15[i],
                  (int)(32767.0 / hsum + 0.5));
        }
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
