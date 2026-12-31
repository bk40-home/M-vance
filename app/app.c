/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Kris Bishop (bk40-home) */
/* JT-80x0 on fm1-base: the app is firmware/src/mvance.c, the same source as the Dinghy build but for MV_FM1BASE, on
 * fm1-kit's fk_base. The engine is dsp.c and fltx.c, built apart at -O2. */
#include "jt_build.h"
#ifndef JT_VERSION
#define JT_VERSION "0.0"                         /* (build-base.sh has it from --release or the last tag) */
#endif
#define APP_VER JT_VERSION                       /* digits: the SysEx identity the web pages read (mv_xfer.h) */
#include "../third_party/fm1-kit/firmware/fk_base/fk_base_names.h"
#include "jt_font.h"                             /* JT's own FONT_S and FONT_L: fm1-base has two of those names */
#if defined(MV_STACKS) && MV_STACKS && !defined(PLAT_HOST)   /* a measuring build: .\flash.ps1 -Defs "-DMV_STACKS=1" */
/* the DEBUG page's STACK row: the most each has used, as platform.c's stk_used (0 the main loop's, 1 the interrupts',
 * 2 the second core's, 3 none here), from fm1-base's marks (fm1.toml crash_history; plat.h plat_stack_left) */
extern char _ustack_top[];                        /* (the linker script; the others: fm1_guard.h) */
#define STK_N 4u
static uint32_t stk_used(uint32_t k)
{
    const int32_t left = k < 3u ? plat_stack_left((int)k) : -1;
    const uint32_t size = k == 0u ? (uint32_t)(_ustack_top - _ustack_lo) : k == 1u ? (uint32_t)(_sstack_top - _sstack_lo)
                                  : FM1_CPU1_USTACK_BYTES - 256u;
    return left < 0 ? 0u : size - (uint32_t)left;
}
#endif
#include "../firmware/src/mvance.c"

/* the faces of fm1-base's own screens (start, update, crash): APP_SYS_TEXT, base/device/sys_text.c
 * (the simulator has no such screens) */
#ifndef PLAT_HOST
static const felucca_font_t *jt_sys_face(int face) { return face == SYS_BIG ? &FONT_L : face == SYS_B ? &FONT_TTL : &FONT_S; }
static int32_t app_sys_h(int face) { return jt_sys_face(face)->h; }
static int32_t app_sys_w(int face, const char *s) { return text_w(jt_sys_face(face), s); }
static void app_sys_text(int32_t x, int32_t y, int face, const char *s, uint16_t c) { cv_text(x, y, jt_sys_face(face), s, c); }
#endif

int mv_core1_start(uint32_t power_ok, uint32_t early);   /* dsp.c; no second core: 8 voices on one (mv_nv_avail) */
#define FK_BASE_START() (app_started = 0, usb_host = 0, usb_bad = 0, (void)mv_core1_start(1u, 0u))
#define FK_BASE_REDRAW() (dock_full = 1)
#define FK_BASE_SYSEX_OURS(p, n) ((n) && ((p)[0] == 0x41u || (p)[0] == 0x7Eu))   /* Roland's, "who is there" (platform.c) */
/* before an update or a restart: all notes out, and the pedal's held ones forgotten */
#define FK_BASE_PANIC() (mv_engine_all_off(&eng), fk_sus_init(&sus))
#include "../third_party/fm1-kit/firmware/fk_base/fk_base_app.c"
#include "jt_font_end.h"                         /* after the app: main_fm1.c draws with fm1-base's own */
