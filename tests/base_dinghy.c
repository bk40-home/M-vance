/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Kris (bk40-home) */
/* JT-80x0's own simulator (tests/host.c), for tests/base_same.py: the same app, and what it saved written at the end as
 * the FM-1's flash would hold it (OUT.flash: 1 MiB, records at Dinghy's places), to set beside fm1-base's flash_dump.
 * The records' format is platform.c's; fm1-kit's fk_base tests hold fk_base.h to that file itself, byte for byte. */
#include "../firmware/src/mvance.c"
static uint8_t bd_img[1u << 20];
static uint32_t bd_crc(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k;
    while (n--) for (c ^= *p++, k = 0; k < 8u; k++) c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    return ~c;
}
static void bd_rec(uint32_t at, uint32_t magic, const uint8_t *a, int tail)   /* a: host_save's (used, length, bytes) */
{
    uint32_t n = a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16, h[3];
    if (!a[0]) return;
    h[0] = magic; h[1] = tail ? bd_crc(a + 4, n) : n; h[2] = bd_crc(a + 4, n);
    memcpy(bd_img + at, h, tail ? 8u : 12u);
    memcpy(bd_img + at + (tail ? 8u : 12u), a + 4, n);
}
static void bd_dump(void)
{
    char name[512];
    uint32_t i, k;
    FILE *f;
    memset(bd_img, 0xFF, sizeof bd_img);
    bd_rec(0xFC000u, STORE_MAGIC, host_set, 0);
    for (i = 0; i < NBLOB; i++) {
        bd_rec(0xF4000u + i * 0x1000u, STORE_MAGIC, host_blob[i], 0);
        bd_rec(0xF4000u + i * 0x1000u + 0x1000u - 116u, 0x4C494154u ^ STORE_MAGIC, host_tail[i], 1);
    }
    for (i = 0; i < NSLOT; i++) {
        bd_rec(0x97000u + i * 0x4000u, 0x544F4C53u ^ STORE_MAGIC, host_slot[i], 0);
        for (k = 0; k < SLOT_SECT; k++) bd_rec(0x97000u + i * 0x4000u + k * 0x1000u, 0x43455353u ^ STORE_MAGIC, host_ssec[i][k], 0);
    }
    snprintf(name, sizeof name, "%s.flash", host_out);
    if ((f = fopen(name, "wb"))) { fwrite(bd_img, 1, sizeof bd_img, f); fclose(f); }
}
__attribute__((constructor)) static void bd_init(void) { atexit(bd_dump); }
