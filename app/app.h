/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Kris Bishop (bk40-home). The contract's half after fm1-base's template (MPL-2.0, Charles Vestal) */
/* JT-80x0 on fm1-base: what the platform calls (app.c) and where it keeps its own objects. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "JT-80X0"
#define APP_TAGLINE "The JP-8080's sound on the FM-1"
#define APP_SPLASH_RGB RGB(255, 128, 0)
#define APP_BLOCK 256u                   /* frames per audio block: 5.8 ms at 44.1 kHz, as on Dinghy */
#define APP_CANVAS_PX (240u * 64u)       /* the biggest box drawn at once, as Dinghy's CV_MAX: 30 KB, not 67 */
#define APP_TOUCH                        /* velocity and pressure from the keys (lib/touch.h) */
#define APP_SYS_TEXT                     /* fm1-base's own screens in JT's faces (app.c): its fonts, 37 KB, stay out */
#define APP_BLIT_GAP                     /* MIDI in between two strips of the screen, as Dinghy's LCD_IDLE */
#define APP_USB_CAPTURE                  /* the USB recording at Dinghy's level (app_usb_capture) */
#define BLE_DEVICE_NAME "JT-80x0"        /* "JT-80x0 XXXX" */
#define APP_BLE_AT_BOOT fk_base_ble_at_boot()   /* Bluetooth at power-on: as GLOBAL has it */
int fk_base_ble_at_boot(void);

/* the platform's own objects only (the panel's calibration, Bluetooth's address): clear of Dinghy's slots
 * (0x97000..0xB6FFF), blobs (0xF4000..0xFBFFF) and settings (0xFC000), which fk_base.h reads and writes in place */
enum { OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };
#define APP_STORE_MAP {0xDC000u, 0xDE000u}

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
const int32_t *app_usb_capture(const int32_t *lr, uint32_t n);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#define APP_TICK_FAST                    /* MIDI clock out at its own moment (midi_rt_at) */
void app_tick_fast(void);

#define APP_USB_HOST_NO_RAW             /* a USB controller's packets as MIDI only: 256 B of RAM saved */

#define APP_SYSEX                        /* the program transfer, the sequences, the pages' link (mv_xfer.h, mv_seqx.h) */
int app_sysex(const uint8_t *p, uint32_t n);
