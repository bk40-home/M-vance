/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 for the Loom (mutiny.audio): the simulator's platform (sim/mv_websim.c), driven by the calls the Loom makes
 * (loom-port-kit RECIPE.md "What the Loom calls") instead of by JavaScript. Time passes only inside web_render. */
#define RING_FRAMES 512u                        /* one 256-frame buffer ahead, as the FM-1's DMA */
#define main mv_loom_main                       /* (the simulator's own start: not used) */
#include "../firmware/src/mvance.c"
#undef main
#define WEB __attribute__((used, visibility("default")))
static float lo_l[1024], lo_r[1024], lo_ring[2];
static uint32_t lo_btn;
static uint16_t lo_fb[240 * 240];
static int32_t lo_q12 = 2048;

WEB void web_boot(void) { app_main(); }         /* the start-up, and the first pass */
WEB void web_render(uint32_t n)
{
    uint32_t i;
    if (n > 1024u) n = 1024u;
    for (i = 0; i < n; i++) {
        float g = (float)lo_q12 * (1.0f / 4096.0f);
        while (!wsim_pull(lo_ring, 1)) app_main();
        lo_l[i] = lo_ring[0] * g;
        lo_r[i] = lo_ring[1] * g;
    }
}
WEB float *web_out_l(void) { return lo_l; }
WEB float *web_out_r(void) { return lo_r; }
WEB void web_keys(uint32_t mask) { wsim_keys(mask); }
WEB void web_buttons(uint32_t mask)             /* bit = BTN_*: the FM-1's own panel ids */
{
    uint32_t k;
    for (k = 0; k < 14u; k++) if ((mask ^ lo_btn) >> k & 1u) wsim_btn((int)k, (int)(mask >> k & 1u));
    lo_btn = mask;
}
WEB void web_enc(uint32_t i, int32_t n) { if (i < HOST_NENC) wsim_enc((int)i, n); }
WEB void web_master(uint32_t v) { uint32_t k = v >> 2; if (k > 1023u) k = 1023u; lo_q12 = (int32_t)((k * k) >> 8); }   /* platform.c's taper */
WEB void web_midi_in(uint32_t port, uint32_t p)
{
    uint32_t st = p >> 8 & 0xFFu;
    (void)port;
    if (st >= 0x80u && st != 0xF0u && st != 0xF7u) wsim_midi((int)st, (int)(p >> 16 & 0x7Fu), (int)(p >> 24 & 0x7Fu));
}
WEB uint16_t *web_fb(void)
{
    uint32_t i;
    for (i = 0; i < 240u * 240u; i++) lo_fb[i] = (uint16_t)(fb[i] >> 8 | fb[i] << 8);
    return lo_fb;
}
WEB uint32_t web_now(void) { return fm1_ms; }
WEB uint32_t web_lit_buttons(void) { return (uint32_t)host_leds & 0x3FFFu; }
WEB uint32_t web_lit_keys(void) { return (uint32_t)(host_leds >> 14) & 0x07FFFFFFu; }
WEB uint32_t web_dim_buttons(void) { return 0; }
WEB uint32_t web_dim_keys(void) { return (uint32_t)(host_glow >> 14) & 0x07FFFFFFu; }
