/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 (formerly M-vance): a JP-8080 style synth for the M-VAVE FM-1 (JT-8000 DSP, ported to fixed point), built on Dinghy.
 * Stage 6 start: the M-vance voice engine v0 (mv_voice.c) plays the 248-byte JP patch; the parts not ported yet
 * are listed there. The patch is the INIT patch until SysEx / the panel can change it; the JP CCs edit it.
 * Dinghy's note: the smallest FM-1 firmware to build your own on. A sine wave on the keys, and that is all.
 * This is the file to change. Everything below it (platform.c) is done: updates, the USB rescue,
 * MIDI (USB, the TRS jack), USB audio, keys, knobs, LEDs, the screen, flash storage; the FM-1 and the SMK-37.
 *
 *   keys       play the engine (MV_NV voices); the notes go out over USB-MIDI too, on the MIDI channel
 *   OCT- OCT+  the octave (kept in flash); the other one pressed while the first is held: PART SELECT (mv_ui.h,
 *              Kris 6 Nov: OCT- LOWER, OCT+ UPPER, both BOTH; the first press's octave step is undone)
 *   panel      (mv_ui.c, Stage 7) the JP-8080's sections as pages: LFO EDIT ENV SEL FX GLO step through their
 *              section's pages (the button lit), HOME the home screen, ALGORITHM every page in turn; KNOB1..4 edit
 *              the page, SELECT single steps on the last one touched; edits go out as the JP CCs. GLOBAL: the MIDI
 *              channel (OMNI: in all, out 1; 1..16, kept in flash) and the voice limit (1..8, for the meter).
 *              PERFORM (GLO, Kris 3 Nov): a program is a performance (UPPER + LOWER patch, SINGLE / DUAL / SPLIT,
 *              mv_voice.h); touching SPLIT and pressing a key sets the split to that key; PANEL picks the part the
 *              pages and the CCs in edit
 *   HOME       (mv_home.c, Kris 3 Nov) the saw-fan header, the program (layered: both names), KNOB1..4 CUTOFF,
 *              RESO, DELAY send, REVERB, the voices, a scope of the output
 *   PRESETS    the programs, 1..64 (mv_prog.h: the factory set is docs/presets/ (a .mid or .syx) via tools/mid2bank.c); the
 *              number and name on the home screen, * when edited (SAVE lit: edits not written). MIDI program change
 *              in (on the channel) selects one, and a selection goes out as one
 *   SAVE       its page: TO, CURSOR / CHAR (the name), MODE WRITE / SWAP (reorder) / FACTORY; SAVE again does it,
 *              written to flash once nothing sounds
 *   ARP        a tap: the arpeggiator on / off (lit); held 0.5 s: its pages (mv_arp.h, Skiff's arp). TEMPO on GLOBAL;
 *              a MIDI clock, while it comes, sets the tempo instead, and START restarts the pattern
 *   SEQ        (Kris 6 Nov, mv_seq.h) its page: LENGTH (the selected track's), QUANT, MUTE L / U. PLAY: the
 *              transport (lit while running, a blink each beat). REC: a tap arms / disarms the selected track (lit
 *              while one is armed), held 1 s: CLEAR it (REC again: yes). MIDI START / CONTINUE start it from bar 1,
 *              held to the clock's pulses; STOP stops it. The settings are kept in flash, the notes are not (RAM).
 *              SEQ 2/2 (phase 2): the piano roll (mv_roll.h) and TRANSPOSE / ROOT: a transposing track's keys set its
 *              offset (key - ROOT) instead of playing. SEQ 3/3 (phase 3): the clips (mv_clip.h): SAVE does LOAD / SAVE;
 *              a SAVE is written to flash at the next STOP, once nothing sounds
 *   MV_PROFILE build (DINGHY_DEFS=-DMV_PROFILE=1 ./build.sh): DEBUG adds where the time goes, OSC / FLT / ETC
 *              as % of the buffer (average); off (the default), none of it is compiled in
 *   DEBUG      GLO's last page (mv_debug.h): render time of a 5.8 ms buffer, average of the last 1/4 s (us, %) and
 *              the peak held over the last 3 s (%, orange past 90 %), voices sounding / the limit, octave, MIDI
 *              channel, where notes came from, an incoming clock, the firmware version. No footer elsewhere
 *   MASTER     the volume (platform.c)
 *   MIDI in    notes from USB or the TRS jack play the engine; pitch bend (BEND UP / DOWN of the patch), CC1 mod
 *              wheel (brings LFO2 in), the JP MODE2 CCs edit the patch; a MIDI clock shows its tempo and blinks
 *              DEBUG; START / STOP run the sequencer (PLAY shows the sequencer now: Kris 6 Nov, 7a)
 *   SMK-37     the keys, the outer keys too, the pads (white keys F3..G5, lit while they sound), the pitch wheel
 *              bends by the patch's BEND UP / DOWN
 *
 * Rules of the road (the chip has no FPU and no libgcc): integers only, no float, no 64-bit division.
 * tests/host.c runs this file on a computer: the screen as a PNG, the sound as a WAV.
 * What platform.c offers: docs/API.md. The chip's rules: docs/RULES.md. */
#ifndef MV_FM1BASE                             /* on fm1-base (app/): app.h names it, fm1-kit's fk_base is the platform */
#define APP_NAME "JT-80X0"                     /* the rescue and crash screens (platform.c) */
#define FK_BLE_NAME "JT-80x0"                   /* Bluetooth MIDI: "JT-80x0 XXXX" (platform.c, fm1-kit fk_ble) */
#endif
#define STORE_MAGIC 0x434E564Du               /* "MVNC": our settings never read another fork's (store.h) */
static void app_idle(void);
#define LCD_IDLE app_idle                       /* while the screen's DMA runs: MIDI in (platform.c) */
#include <stdint.h>
#include "mv_build.h"                          /* the build switches: MV_DEBUG, MV_XFER, MV_DLY_MS (fm1-dock, 12 Nov) */
#if MV_PROFILE && !MV_DEBUG
#error "MV_PROFILE shows on the DEBUG page: it needs MV_DEBUG=1"
#endif
#if MV_XFER
static void app_sysex(const uint8_t *p, uint32_t n);
#ifndef MV_FM1BASE                             /* (there app.h has APP_SYSEX) */
#define APP_SYSEX app_sysex                     /* a Roland SysEx from USB: the program transfer (mv_xfer.h) */
#endif
#endif
#ifdef MV_FM1BASE
#include "../../third_party/fm1-kit/firmware/fk_base/fk_base.h"   /* Dinghy's names on fm1-base's plat.h */
#else
#include "platform.c"
#endif
#ifndef FK_BLE
#define FK_BLE 0                                /* (platform.c sets it on the FM-1) */
#endif
#if !FK_BLE                                     /* (a computer, the browser, fm1-dock, --no-ble: no Bluetooth) */
enum { FK_BLE_OFF, FK_BLE_ADV, FK_BLE_LINKED };
static void fk_ble_enable(int on) { (void)on; }
static int fk_ble_state(void) { return FK_BLE_OFF; }
#endif
/* ---- the USB port (J3, 31 Dec 2026, on fm1-base; as M-Vsynth2's): the computer's, or the host of a class-compliant USB-MIDI
 * controller. The FM-1 gives the port no power: the controller needs its own, by a powered hub or adapter. Meanwhile no
 * computer: no USB audio, web pages, CLK OUT or update. Bluetooth and the TRS jack go on. GLOBAL 2/2 USBHOST; never kept, so
 * every start is the computer's and an update always gets in */
#if defined(MV_FM1BASE) && FM1B_USB_HOST
#define MV_USB_HOST 1
static uint8_t usb_host, usb_bad;               /* USBHOST ON; what is plugged in is no MIDI device */
static const char *usb_word(void)
{
    return !usb_host ? "OFF" : plat_usb_host_state() == USBH_CONNECTED ? "LINKED" : usb_bad ? "NO MIDI" : "ON";
}
#else
#define MV_USB_HOST 0
#endif
#include "mv_patch.h"                          /* the JP-8080 patch: table, CC map, SysEx (Stage 4) */
#include "mv_voice.h"                          /* the voice engine; its code is mv_dsp.c, built apart at -O2 */
#include "../../third_party/fm1-kit/firmware/fk_sustain/fk_sustain.h"   /* the sustain pedal, CC64 (Kris 25 Nov: all engines) */
#include "mv_prog.c"                           /* the programs: in this unit, it saves with platform.c (static) */
#if MV_XFER
#include "mv_xfer.c"                           /* the program transfer over SysEx (Kris 4 Nov: F1 + F2) */
#endif
#if MV_SEQ
#include "mv_clip.c"                           /* the sequencer's clips (Kris 6 Nov, phase 3): saves with platform.c */
#include "mv_sedit.c"                          /* SEQ EDIT: a track's notes edited (Kris 16 Dec) */
#include "mv_link.c"                           /* the programs' sequence links (Kris 16 Dec): flash slot 2 */
                                                /* (mv_ramp.c, the automation's ramps: in mv_dsp.c, with the engine, whose
                                                   SEQ GATE ramps use it too: Kris 21 Dec) */
#endif
#define MV_SEQX (MV_XFER && MV_SEQ)            /* the editor page's sequence transfer (mv_seqx.h, Kris 20 Nov) */
#if MV_SEQX
#include "mv_seqx.c"                           /* the tracks and clips over SysEx: area 04 (uses mv_clip's rec) */
#endif
#include "mv_ui.c"                             /* the panel pages: in this unit, it draws with gfx.c (static) */
#include "mv_home.h"                           /* the home screen (its code: after the colours, below) */
#if MV_DEBUG
#include "mv_debug.h"                          /* the DEBUG page (its code: after the colours, below) */
#endif
#if MV_SEQ
#include "mv_roll.h"                           /* the piano roll, SEQ 2/2 (its code: after the colours, below) */
#endif
#if BOARD_SMK37
#include "smk_wheel.h"
#endif

/* ---- the sound: the M-vance engine (mv_voice.c). The ISR renders; the main loop only queues notes. */
static mv_engine_t eng;
#include "mv_loom.h"                           /* the Loom build: what a cable holds (MV_LOOM 0: nothing) */

#if MV_DEBUG
/* render-time meter: the ISR times each buffer with the 24 MHz counter and keeps a sum, a count and the peak;
 * the main loop reads and clears them (the clear is a request the ISR carries out, so only the ISR writes) */
static volatile uint32_t cpu_sum, cpu_n, cpu_peak, cpu_clear;
static uint32_t dbg_c1_pc, dbg_wait_pc;         /* per core: CPU1's render, CPU0's wait at the join, % of the buffer */
#endif

/* the home scope's ring (mv_home.h): the ISR writes (L+R)/2 of every 2nd frame after the render, the main loop
 * reads a snapshot; scope_on (the main loop sets it while HOME shows) keeps the ISR from doing it otherwise */
static int16_t scope_ring[MV_SCOPE_N];
static volatile uint32_t scope_w, scope_on;

#if MV_PROFILE
uint32_t mv_prof_ticks(void) { return fm1_ticks(); }   /* the engine's stage timer (mv_voice.c, MV_PROFILE only) */
#endif

/* ---- MIDI clock out (Kris 7 Nov, DAW use, 3a): 24 F8 a quarter note while CLK OUT is on and the FM-1 runs on its own
 * tempo, counted on arp_beat (a quarter in samples: the arp's and the LFO sync's own clock), so the computer and the
 * arp stay locked. Per buffer: the frame each F8 falls on goes to midi_rt_at (platform.c), which sends it at that
 * moment. PLAY: the F8s still waiting are dropped, and START then beat 1's F8 go at this buffer's frame 0, in order. mco_acc counts frames x 24 since the last F8; one falls every arp_beat of it (exact: no rounding drift).
 * Cost: a compare per buffer while off; a divide per buffer while on. */
static volatile uint32_t mco_live;              /* main loop: CLK OUT on and no clock coming in (or CLOCK INT) */
static volatile uint32_t mco_sync;              /* main loop: PLAY: START and beat 1 at the next buffer's start */
static uint32_t mco_acc;                        /* ISR only */
static void mco_block(uint32_t n)               /* audio ISR, once a buffer of n frames */
{
    uint32_t beat = eng.arp_beat, f = 0, need;
    if (!mco_live || !beat) { mco_acc = 0; return; }   /* off (switched on: the first F8 one tick later) */
    if (mco_sync) {                             /* PLAY: the waiting F8s out of the way, START, beat 1's F8 at frame 0 */
        mco_sync = 0;
        midi_rt_flush();
        midi_rt_at(0, 0xFAu);
        mco_acc = beat;
    }
    for (;;) {                                  /* (at most one F8 a buffer at 240 BPM: the loop ends at once) */
        need = mco_acc >= beat ? 0u : (beat - mco_acc + 23u) / 24u;   /* frames to the next F8 */
        if (f + need >= n) { mco_acc += 24u * (n - f); return; }
        f += need;
        midi_rt_at(f, 0xF8u);
        mco_acc = mco_acc + 24u * need - beat;  /* (0..23: the part of a frame past the F8) */
    }
}

static void app_audio(int32_t *out, uint32_t n)
{
#if MV_DEBUG
    uint32_t t0 = fm1_ticks(), dt;              /* the meter's start (MV_DEBUG: off, no timing at all) */
#endif
    mco_block(n);                               /* the MIDI clock out (nothing while CLK OUT is off) */
    mv_engine_render(&eng, out, n);
    if (scope_on) {                             /* the scope: 1 store per 2 frames (n is even: 256) */
        uint32_t i, w = scope_w;
        for (i = 0; i + 1u < n; i += 2u) {
            int32_t m = (out[2u * i] + out[2u * i + 1u]) >> 1;
            scope_ring[w++ & (MV_SCOPE_N - 1u)] = (int16_t)(m > 32767 ? 32767 : m < -32768 ? -32768 : m);
        }
        scope_w = w & (MV_SCOPE_N - 1u);
    }
#if MV_DEBUG
    dt = fm1_ticks() - t0;                      /* (wraps safely: unsigned subtraction) */
    if (cpu_clear) {
        cpu_sum = 0; cpu_n = 0; cpu_peak = 0; cpu_clear = 0;
#if MV_PROFILE
        eng.prof_osc = 0; eng.prof_flt = 0;
#endif
    }
    cpu_sum += dt;
    cpu_n++;
    if (dt > cpu_peak) cpu_peak = dt;
#endif
}

/* ---- notes (main loop) */

static int quiet(void) { return mv_engine_quiet(&eng); }   /* nothing sounds, not even a release */

/* ---- the screen: the home screen (mv_home.c), the DEBUG page (mv_debug.c) */
#define C_ACC RGB(255, 128, 0)                  /* M-vance orange (as the JT-8000 controller's accent) */
#define C_KEY RGB(210, 210, 210)
#define C_OFF RGB(90, 90, 90)
#define KEY0 53u                                /* key 0 = F3 */
#include "mv_home.c"                           /* the home screen (Kris 3 Nov, H1): after the colours it draws with */
#if MV_UI_KIT
#include "mv_kit.c"                            /* the screen kit (Kris 14 Nov: fm1-port/mvance-kit-ui-plan-2026-11-14.md):
                                                   knobs, graphs, themes; the roll below draws in its colours */
#endif

/* the buttons that light for the page shown (the section buttons, HOME and SEQ) */
static const uint8_t UI_LED_BTN[8] = {BTN_HOME, BTN_LFO, BTN_EDIT, BTN_ENV, BTN_SEL, BTN_FX, BTN_GLO, BTN_SEQ};

/* the buffer's length in us: 256 frames at 44.1 kHz = 5.8 ms (the CPU figures are % of it) */
#define BUF_US (HALF_FRAMES * 1000000u / FS)
#if MV_DEBUG
#include "mv_debug.c"                          /* the DEBUG page (GLO): the meter and the status, off the other screens */
#endif
#if MV_SEQ
#include "mv_roll.c"                           /* the piano roll (SEQ 2/2, Kris 6 Nov: sequencer phase 2) */
static mv_roll_t roll __attribute__((section(".pool")));   /* what it shows (main loop only). In the pool
                                                   (zeroed at boot, as .bss): 6 KiB of RAM for the
                                                   second core's stacks (Kris 15 Nov) */
#endif

/* ---- MIDI in: from the main loop, and from app_idle while the screen draws (idle_ok) */
/* what survives a power-off (up to SECTOR_MAX bytes): the octave, the MIDI channel, the reverb's and the arp's settings
 * and the tempo (global: the JP patch has neither; Kris 2 Nov R3a, 1 Nov 6a). A load needs the size to match, so a new
 * field resets everything once: SPARE bytes are kept for the next ones (take one from it, keep the size). This
 * layout (34 bytes) is new with the arp: the first boot after it starts from the defaults, once */
#define SPARE 14u
static struct { uint8_t oct, ch, rv[MV_RV_N], arp[MV_ARP_N], tempo, prog, bank[4], seq[MV_SQ_N], seqf, midi,
                theme, colour, spare[SPARE - 8u - MV_SQ_N];
                uint8_t touch; int8_t vcurve, psens; uint8_t pvelo, ck[MV_CK_N];
#if BOARD_SMK37
                uint8_t fbank, fad[MV_FD_NB * 4u], spare3[3];   /* FADERS (the SMK-37: below) */
#endif
                uint8_t chmode, chlo, chup, notein, clkin, outg, pgmem, arpsync, spare4[8];   /* MIDI 1/2, 2/2, OUT GAIN,
                                                   LAST PG, ARP SYNC (below) */
              } set;
/* touch .. pvelo (Kris 22 Nov): GLO > KEYS. TOUCH 1 ON (velocity and pressure from the keys: fm1-kit fk_touch), CURVE
 * and SENS -5..+5, PATCH VELO 1 ON (the patches' JP VELOCITY offsets: eng.pvelo). The spares were all taken, so the
 * record grew: one from before loads by its old size (KEYS_OLD), with all four 0: OFF, 0, 0, OFF. spare2: 4 for the
 * next ones (take one, keep the size) */
#define KEYS_OLD __builtin_offsetof(__typeof__(set), touch)
/* ck (Kris 3 Dec, B3): the metronome's CLICK, LEVEL, COUNT-IN (SEQ 4/4; eng.ckb), three of spare2's four: the record's
 * size is the same. One from before has 0 0 0 there, read as the defaults (OFF, 80, OFF). GDEPTH (Kris 21 Dec): the
 * last of spare2, kept as 127 - the depth, so a record from before (0 there) plays its gates as before (127) */
_Static_assert(MV_CK_N == 4u, "CLICK's settings fill spare2's four bytes: the record's size stays");
#if BOARD_SMK37
/* fbank, fad (Kris 28 Nov, #6, the SMK-37 only): FADER BANK's bank and what each fader of each bank edits (mv_fader.h:
 * 0 the bank's default). The record grew again: one from before loads by its old size (FADERS_OLD), with the faders
 * all 0: bank PERF, every fader its default. spare3: 3 for the next ones */
#define FADERS_OLD __builtin_offsetof(__typeof__(set), fbank)
#define SET_LOAD_OLD0() (settings_load(&set, FADERS_OLD) && settings_load(&set, KEYS_OLD))
static mv_fader_t fdr;                          /* the faders' pickup (main loop only) */
#else
#define SET_LOAD_OLD0() settings_load(&set, KEYS_OLD)
#endif
/* chmode .. clkin (Kris 14 Dec, user feedback: claude/jt80x0-midi-page-delivery-2026-12-14.md): CH MODE and the locked
 * LOWER CH / UPPER CH (MIDI 1/2), NOTE IN and CLOCK IN (MIDI 2/2); mv_ui.h MV_CHM_* / MV_IN_* / MV_CLK_*. The spares
 * were gone (spare2: 1, the SMK-37's spare3: 3; not enough for 5), so the record grew by a block of 16: one from before
 * loads by its old size (MIDI_OLD), with the block all 0: CH MODE PERF, NOTE IN ALL, CLOCK IN AUTO (or OFF where the
 * record had CLOCK INT), the locked channels their defaults. spare4: 11 for the next ones (take one, keep the size) */
#define MIDI_OLD __builtin_offsetof(__typeof__(set), chmode)
/* outg (Kris 18 Dec 2026, GLOBAL 1/2 OUT GAIN): one of spare4's, the record's size the same. Kept as MV_OUTG_* + 1, so a
 * record from before (0 there) gets the default: +6 dB (the dock module: 0 dB, the host mixes it). spare4: 10 left */
#ifndef OUTG_DEF                                /* (a test build may set it: -DOUTG_DEF=MV_OUTG_0DB) */
#ifdef DINGHY_DOCK
#define OUTG_DEF MV_OUTG_0DB
#else
#define OUTG_DEF MV_OUTG_6DB
#endif
#endif
/* pgmem (Kris 18 Dec 2026, GLOBAL 2/2 LAST PG): one more of spare4's, the size the same. A record from before has 0
 * there: OFF, the default (a section button opens on its first page). spare4: 9 left.
 * arpsync (Kris 29 Dec 2026, ARP 3/3 SYNC): one more, the size the same. A record from before has 0 there: KEY, the
 * default, as the arp was. spare4: 8 left */
#define SET_LOAD_OLD() (settings_load(&set, MIDI_OLD) && SET_LOAD_OLD0())
/* midi: one more spare (Kris 7 Nov, DAW use, 6a): the MIDI page's MV_MIDI_* bits (mv_ui.h). A record from before has 0
 * there: LOCAL ON, CLOCK AUTO, CLK OUT OFF, which is how it behaved.
 * LOCAL is never kept (Kris 8 Nov): every power-up starts LOCAL ON, so a keyboard left silent after a DAW session is
 * never a mystery. OFF lasts until the power goes; CLOCK and CLK OUT are kept. MIDI_KEPT is what flash holds */
#define MIDI_KEPT (MV_MIDI_MASK & ~MV_MIDI_LOCALOFF)
/* theme, colour: two more spares (Kris 14 Nov, the screen kit: GLOBAL 2/2). A record from before has 0 there: AMBER,
 * THEME, the kit's defaults. Only MV_UI_KIT builds read or write them (the record's size is the same either way) */
/* prog: one of the spares (34 bytes still: the record loads as before). bank: 4 more (A1, Kris 3 Nov), the factory
 * bank the saved programs belong to (mv_prog_factory_id, little-endian; 0 = not recorded yet). seq: 5 more (Kris
 * 6 Nov, 6a), the sequencer's settings (MV_SQ_*): a record from before has 0 there, which no LENGTH is, so it gets
 * the defaults. seqf: one more (Kris 7 Nov, 2a): 1 = LENGTH in bars (1..32); 0, a record from before, had the
 * codes 1..4 for 1 / 2 / 4 / 8 bars, converted once at boot (and saved: converted twice would be wrong) */
#define SEQF_BARS 1u
static mv_prog_t prog MV_POOL;                  /* the 64 programs (flash blobs 0..7, slot 0). Main loop only: in the
                                                   pool, zeroed at boot as .bss (Kris 28 Nov: 32.8 KB of RAM, 3a) */
#if MV_SEQ
static mv_clip_t clips __attribute__((section(".pool")));   /* the sequencer's 16 clips: their directory, a SAVE waiting (slots 1, 3).
                                                   Main loop only: in the pool (Kris 28 Nov, RAM) */
static uint32_t clip_req;                       /* a CLIP LOAD / SAVE to do (MV_CL_* + 1; 0 none): kept until it is
                                                   taken (a LOAD waits for the ISR, a SAVE for a steady copy) */
#endif
static uint32_t idle_ok, midi_src, clk_n, clk_t0, clk_bpm, clk_run, clk_beat_ms;
static uint32_t clk_last, clk_seen;            /* fm1_ms of the last F8 in, and one has come: CLK OUT stays quiet
                                                   while a clock arrives (CLOCK AUTO), so it never echoes one back */
static uint32_t clk_src;                        /* the port the last F8 taken came from (midi_get's 1..3): CLOCK IN
                                                   moved off it lets the clock go (Kris 14 Dec) */
static uint32_t clk_rt_t;                       /* fm1_ms of the last clock / START / STOP taken: CLK IN AUTO holds to
                                                   clk_src's port until it has been quiet 2 s (Kris 14 Dec: "there is
                                                   usually only one master, so grab the first") */
/* the MIDI notes sounding, by note number (Kris 14 Dec, hanging notes): 0 none, else MIDI_ON | the parts it went to
 * (MV_TO_*, << 4) | its channel (0..15). A note-off on the same channel ends it where its note-on went, whatever
 * CH MODE, the channels, the program or NOTE IN say by then (as a key remembers its channels: held_ch) */
#define MIDI_ON 0x80u
static uint8_t midi_on[128];
/* The MIDI clock's tempo, averaged over its last 4 quarter notes (Kris 5 Nov, fix 2). One quarter is timed on the
 * 1 ms tick, so it reads e.g. 461, 462, 461 .. ms at 130 BPM: taken alone, the arp's beat and every synced LFO1 step
 * changed on almost every beat (and mv_engine_sync redid its 64-bit divide each time). The sum of 4 has 0.25 ms
 * resolution and stays put while the clock is steady; a new tempo is fully followed after 4 beats.
 * clk_qwin: the last 4 quarters (ms), a ring at clk_qi; clk_qn: how many are in it (0..4); clk_qsum: their sum. */
static uint32_t clk_qwin[4], clk_qi, clk_qn, clk_qsum;

static mv_ui_t ui;                              /* the panel pages (mv_ui.c) */
#if MV_SEQ
/* SEQ EDIT (SEQ 3/5, Kris 16 Dec: step 2 of claude/jt80x0-seq-update-combined-plan-2026-12-16.md; mv_sedit.h). While the
 * page shows, the selected track is copied in (again whenever something else changed it); the page's knobs, buttons
 * and keys edit the copy; each change goes back to the ISR (mv_seq_edit, through seq_lbuf) once the knobs have rested
 * SED_REST_MS, so a turn cuts the sounding notes once, not at every detent. Nothing records while the page shows */
#define SED_REST_MS 120u
static mv_sed_t sed MV_POOL;                    /* the copy (6 KB: notes, their undo, the points) */
static uint8_t sed_was, sed_wait, sed_long;     /* the page showed last pass; a hand-back not yet taken by the ISR; the
                                                   track can't be edited (a flash clip over MV_SEQ_NEV events) */
static uint32_t sed_sver, sed_done, sed_cseen, sed_t;   /* seq.ver as the copy knows it; the notes' version handed back;
                                                   the version last seen and when it moved (the rest) */

static uint32_t sed_grid(void)                  /* the step: QUANT's (OFF: a 1/16) */
{
    static const uint8_t G[MV_SQQ_N] = {24, 24, 48, 16, 32};
    const uint32_t q = eng.seqb[MV_SQ_QUANT];
    return q < MV_SQQ_N ? G[q] : 24u;
}

/* the selected track into the copy: 1 in; 0 not now (the ISR busy, or it wrote meanwhile: the next pass); -1 never
 * (a flash clip longer than a RAM track) */
static int sed_take(void)
{
    const uint32_t part = mv_ui_track(&ui, &eng), v = eng.seq.ver;
    const mv_seq_track_t *T = &eng.seq.t[part];
    mv_seq_ev_t *ev = eng.seq_lbuf;             /* (the scratch: the main loop's while seq_load is 0) */
    uint32_t n = 0, i;
    if (eng.seq_load) return 0;
    if (T->rom) {                               /* a P / F clip from flash: decoded (the hand-back puts it in RAM) */
        mv_seq_rd_t rd;
        uint32_t t, nt, vl;
        if (T->rom_n > MV_SEQ_NEV) return -1;
        mv_seq_rd_start(&rd, T->rom, T->rom_bytes);
        while (n < MV_SEQ_NEV && mv_seq_rd_next(&rd, &t, &nt, &vl)) {
            ev[n].tick = (uint16_t)t; ev[n].note = (uint8_t)nt; ev[n].vel = (uint8_t)vl; n++;
        }
    } else {
        const volatile mv_seq_ev_t *src = T->ev;   /* (the ISR's: copied, kept only if nothing moved meanwhile) */
        n = T->n < MV_SEQ_NEV ? T->n : MV_SEQ_NEV;
        for (i = 0; i < n; i++) { ev[i].tick = src[i].tick; ev[i].note = src[i].note; ev[i].vel = src[i].vel; }
    }
    if (eng.seq.ver != v) return 0;
    mv_sed_load(&sed, part, ev, n, mv_seq_len(eng.seqb, part), sed_grid(), T->root, sed.on && sed.part == part);
    sed_sver = v; sed_done = sed_cseen = sed.cver;
    return 1;
}

/* SEQ EDIT, SEL held: key k (0 = F3 .. 26 = G5, by place: the octave does not move them) a command (Kris 17 Dec;
 * the legend: mv_roll.c). The first C's octave the main ones, the keys under it and the top C, D the rest */
static void sed_key_cmd(uint32_t k)
{
    int32_t lo;
    if (!sed.on || sed_long) return;
    switch (k) {
    case 0: mv_sed_cursor(&sed, -1); break;     /* F3   < NOTE */
    case 2: mv_sed_cursor(&sed, 1); break;      /* G3   NOTE > */
    case 4: mv_sed_vel(&sed, -8); break;        /* A3   VEL - */
    case 6: mv_sed_vel(&sed, 8); break;         /* B3   VEL + */
    case 7: mv_sed_move(&sed, -1); break;       /* C4   MOVE < */
    case 9: mv_sed_move(&sed, 1); break;        /* D4   MOVE > */
    case 8: case 10:                            /* C#4 / D#4  VIEW DOWN / UP: an octave */
        lo = (int32_t)ui.roll_lo + (k == 8u ? -12 : 12);
        ui.roll_lo = (uint8_t)mv_clamp(lo, 0, 128 - (int32_t)MV_ROLL_ROWS);
        break;
    case 11: mv_sed_length(&sed, -1); break;    /* E4   SHORTER */
    case 12: mv_sed_length(&sed, 1); break;     /* F4   LONGER */
    case 13: mv_sed_all(&sed); break;           /* F#4  SELECT ALL */
    case 14: mv_sed_pitch(&sed, -1); break;     /* G4   PITCH - */
    case 15: mv_sed_slide(&sed); break;         /* G#4  SLIDE */
    case 16: mv_sed_pitch(&sed, 1); break;      /* A4   PITCH + */
    case 17: mv_sed_undo(&sed); break;          /* A#4  UNDO (again: redo) */
    case 18: mv_sed_delete(&sed); break;        /* B4   DELETE */
    case 19: mv_sed_pitch(&sed, -12); break;    /* C5   OCTAVE - */
    case 21: mv_sed_pitch(&sed, 12); break;     /* D5   OCTAVE + */
    default: break;
    }
}

/* a pass: the page's input applied; the copy handed back once it rests */
static void sed_pass(void)
{
    const int on = mv_ui_edit(&ui);
    if (on && !sed_was) { eng.seq_arm = 0; sed.on = 0; }   /* the page opened: nothing recording; the track in anew */
    sed_was = (uint8_t)on;
    if (sed_wait && !eng.seq_load) { sed_wait = 0; sed_sver = eng.seq.ver; }   /* the ISR took the last hand-back */
    if (on && !sed_wait) {
        const uint32_t part = mv_ui_track(&ui, &eng);
        if (!sed.on || sed.part != part || sed.L != mv_seq_len(eng.seqb, part) || sed.grid != sed_grid() ||
            (eng.seq.ver != sed_sver && sed.cver == sed_done)) {   /* (changed elsewhere, with nothing of ours waiting:
                                                   a LOAD, a CLEAR, a page's write, LENGTH, QUANT, PART SELECT) */
            const int rc = sed_take();
            sed_long = rc < 0;
            if (rc < 0) sed.on = 0;
        }
    }
    if (on && sed.on && !sed_long) {
        if (ui.se_d[0]) mv_sed_cursor(&sed, ui.se_d[0]);
        if (ui.se_ds[0]) mv_sed_grow(&sed, ui.se_ds[0]);
        if (ui.se_d[1]) mv_sed_pitch(&sed, ui.se_d[1]);
        if (ui.se_ds[1]) mv_sed_vel(&sed, ui.se_ds[1]);
        if (ui.se_d[2]) mv_sed_move(&sed, ui.se_d[2]);
        if (ui.se_d[3]) mv_sed_length(&sed, ui.se_d[3]);
        if (ui.se_slide) mv_sed_slide(&sed);
        if (ui.se_del) mv_sed_delete(&sed);
        if (ui.se_undo) mv_sed_undo(&sed);
    }
    ui.se_d[0] = ui.se_d[1] = ui.se_d[2] = ui.se_d[3] = 0; ui.se_ds[0] = ui.se_ds[1] = 0;
    ui.se_slide = ui.se_del = ui.se_undo = 0;
    if (sed.cver != sed_cseen) { sed_cseen = sed.cver; sed_t = fm1_ms; }
    eng.seq_lhold = (uint8_t)(sed.on && sed.cver != sed_done ? 1u << sed.part : 0u);   /* (a link's load waits on them) */
    if (sed.on && sed.cver != sed_done && !sed_wait && !eng.seq_load && fm1_ms - sed_t >= SED_REST_MS) {
        eng.seq_ln = (uint16_t)mv_sed_events(&sed, eng.seq_lbuf);   /* back to the ISR (page shown or not) */
        eng.seq_lrom = 0; eng.seq_lroot = (uint8_t)mv_sed_root(&sed);
        eng.seq_lkind = MV_SEQL_EDIT;
        eng.seq_load = (uint8_t)(sed.part + 1u);
        sed_done = sed.cver; sed_wait = 1;
    }
}
#endif
static uint32_t prog_req = 0xFF;                /* a MIDI program change for the main loop (0xFF none) */

/* ---- the FM-1's own keys (Kris 7 Nov, 1a / 2a): they follow PART SELECT / PANEL in a layered program, and send on
 * the channel of the part they play. UPPER: every key plays UPPER only; LOWER: LOWER only; BOTH: the mode decides as
 * before (DUAL both, SPLIT below the split LOWER); SINGLE: UPPER. A part's channel is its CH UP / CH LO, or the
 * global one where that is GLOBAL (0); MIDI in already listens the same way. A key remembers the channels its
 * note-on went out on, so its note-off goes there even if the part, the mode or a channel moved meanwhile. */
static uint32_t key_parts(uint32_t note)
{
    uint32_t mode = eng.perf[MV_PF_MODE];
    if (mode == MV_KEY_SINGLE || ui.panel == MV_UI_UPPER) return MV_TO_UP;
    if (ui.panel == MV_UI_LOWER) return MV_TO_LO;
    if (mode == MV_KEY_DUAL) return MV_TO_UP | MV_TO_LO;
    return note < eng.perf[MV_PF_SPLIT] ? MV_TO_LO : MV_TO_UP;   /* SPLIT, BOTH: the split key and up is UPPER's */
}
static uint32_t part_ch(uint32_t part)          /* 0..15: a part's MIDI channel out */
{
    uint32_t c = mv_ui_part_chan(&ui, eng.perf, part == MV_PART_LO);   /* (CH MODE: the program's, or the locked) */
    return c && c != MV_CH_OFF ? c - 1u : set.ch ? set.ch - 1u : 0u;   /* (GLOBAL, OFF: the global channel; OMNI
                                                   sends on 1) */
}
/* LOCAL (Kris 7 Nov, DAW use, 1a): with LOCAL OFF the keys only go to MIDI out (the computer sends them back on MIDI in,
 * where they play, arpeggiate and record as any MIDI note). A key remembers whether it played here (KEY_LOCAL beside
 * its channels), so turning LOCAL over while it is held neither leaves a note hanging nor cuts an echoed one short */
#define KEY_LOCAL (1u << 16)
/* CONTROL, the JP's morph (Kris 22 Nov, 5a): the harder of the keys' pressure (src 0) and MIDI channel pressure (src 1);
 * a patch with BEND MORPH ON adds the bend's upper half in the engine */
static uint8_t ctl_src[2];
static void ctl_from(uint32_t src, uint32_t v)
{
    ctl_src[src & 1u] = (uint8_t)(v > 127u ? 127u : v);
    eng.ctl = ctl_src[0] > ctl_src[1] ? ctl_src[0] : ctl_src[1];
}
/* a key down: played on its part(s) (LOCAL ON), sent on their channel(s); returned: the channels (bit per channel) and
 * KEY_LOCAL if it sounds here; 0 nothing */
/* sustain (fk_sustain, Kris 25 Nov): CC64 from USB, the TRS jack or Bluetooth holds the SOUND's note-offs – a key let go
 * and a MIDI note-off – until the pedal comes up; MIDI out is sent as always (the computer sustains its own) */
static fk_sus_t sus;
static void sus_release(void *ctx, uint32_t note, uint32_t mask) { (void)ctx; mv_engine_note_to(&eng, note, 0, mask); }

static uint32_t key_on(uint32_t note, uint32_t vel)
{
    uint32_t to, chm = 0, c;
    if (note > 127u || !vel) return 0;
    to = key_parts(note);
    if (!(ui.midi & MV_MIDI_LOCALOFF)) {        /* LOCAL ON: the sound plays the key */
        fk_sus_note_on(&sus, note);
        mv_engine_note_direct(&eng, note, vel, to);   /* (the JP has no fixed velocity -> amp: it is a morph target) */
        chm = KEY_LOCAL;
    }
    if (to & MV_TO_UP) chm |= 1u << part_ch(MV_PART_UP);
    if (to & MV_TO_LO) chm |= 1u << part_ch(MV_PART_LO);   /* (one channel for both: one note) */
    for (c = 0; c < 16u; c++) if (chm >> c & 1u) midi_send(0x90u | c, note, vel);
    return chm;
}
static void key_off(uint32_t note, uint32_t chm)   /* a key up: its note ends, on the channels its note-on used */
{
    uint32_t c;
    if ((chm & KEY_LOCAL) && fk_sus_note_off(&sus, note, MV_TO_ROUTE))   /* it sounded here (LOCAL ON when it went
                                                   down), and no pedal holds it */
        mv_engine_note_off(&eng, note);         /* (a key-up reaches every part: harmless where it did not play) */
    for (c = 0; c < 16u; c++) if (chm >> c & 1u) midi_send(0x80u | c, note, 0);
}
static uint32_t sel_dirty;                      /* a program was selected: the settings (its number) to save */
#if MV_SEQX
static mv_seqx_t seqx;                          /* the editor page's sequence transfer (mv_seqx.h): a write, a read */
static uint32_t seqx_dirty;                     /* a track it wrote: its LENGTH (the sequencer's settings) to save */
#endif

/* a program into the engine: its two patches and its performance bytes (the ISR reads them live; a new cut of the
 * voices, if the mode or VOICES moved, follows at the next buffer) */
#if MV_SEQ
/* ---- the sequencer's automation played (Kris 20 Nov: fm1-port/mvance-seq-automation-proposal-2026-11-20.md, 5a 6a):
 * each point the ISR played (mv_engine_point) is applied here as the CC it is, through mv_cc_apply (the same path as
 * a CC from MIDI: the screen and the editor page's link follow). A CC a live knob took over (eng.au_take) is skipped
 * until its track's loop goes round. PLAY keeps the sound as it is (au_snap); STOP puts every parameter a point
 * moved back to it (6a: the stored program, or the edit you had when you pressed PLAY). A program change while
 * running takes the new program as the one to go back to */
static mv_patch_t au_snap[2] __attribute__((section(".pool")));   /* both parts' sound at PLAY (main loop only) */
static uint8_t au_moved[2][16];                 /* a bit a CC: a point moved it this run */
static uint8_t au_run;                          /* the transport as last seen here */
/* RAMPS (Kris 19 Dec: claude/jt80x0-seq-cc-ramps-proposal-2026-12-19.md, 2a, the recommendations; mv_ramp.h): a
 * shaped point lands as a STEP point does, then opens a ramp to its CC's next point. The ramp moves its CC here, a
 * main-loop pass at a time, through the same path as a point. Its end is found again whenever the events change
 * (seq.ver: a CLEAR, an edit, a recording, a LOAD), and the ramp goes when its start point has. STOP, a program
 * change, MUTE, a live knob's takeover and the CC's next point end it */
static mv_ramp_tb_t au_rmp[2];                  /* each part's ramps */
static uint32_t au_rver;                        /* seq.ver their ends were found at */
static const uint8_t au_part[2] = {0, 1};       /* (mv_ramp_run's ctx: the part) */
static void auto_forget(void)                   /* the sound as it is now: the one STOP goes back to */
{
    uint32_t i;
    for (i = 0; i < 16u; i++) au_moved[0][i] = au_moved[1][i] = 0;
    au_snap[0] = *LOOM_UP(); au_snap[1] = *LOOM_LO();
    mv_ramp_clear(&au_rmp[0]); mv_ramp_clear(&au_rmp[1]);   /* (a ramp of the old sound ends) */
}
/* a CC into part p's sound, as a point plays it (STOP puts it back) */
static void au_apply(uint32_t p, uint32_t cc, uint32_t v)
{
    au_moved[p][cc >> 3] |= (uint8_t)(1u << (cc & 7u));
    (void)mv_cc_apply(p ? &eng.lower : &eng.patch, cc, v);
}
static void au_ramp_apply(void *ctx, uint32_t cc, uint32_t v) { au_apply(*(const uint8_t *)ctx, cc, v); }
/* part p's ramps: ended by MUTE or a takeover; their ends found (again, when the events moved); then moved on */
static void au_ramps(uint32_t p, uint32_t verchg)
{
    const mv_seq_track_t *T = &eng.seq.t[p];
    mv_ramp_tb_t *b = &au_rmp[p];
    uint32_t k, len = *(const volatile uint16_t *)&T->len, now = *(const volatile uint16_t *)&T->tick;
    if (eng.seqb[MV_SQ_MUTE(p)]) { mv_ramp_clear(b); return; }
    for (k = 0; k < MV_RAMP_N; k++) {
        mv_ramp_t *r = &b->r[k];
        uint32_t v = eng.seq.ver, t1 = 0, v1 = 0, ok;
        if (!r->used) continue;
        if (eng.au_take[p][r->cc >> 3] >> (r->cc & 7u) & 1u) { r->used = 0; continue; }   /* (the knob has it) */
        if (verchg) r->need = 1;
        if (!r->need) continue;
        ok = T->rom ? (uint32_t)mv_ramp_find(0, 0, T->rom, T->rom_bytes, len, r->tick, r->cc, &t1, &v1)
                    : (uint32_t)mv_ramp_find(T->ev, T->n < MV_SEQ_NEV ? T->n : MV_SEQ_NEV, 0, 0, len, r->tick, r->cc,
                                             &t1, &v1);
        if (eng.seq.ver != v) continue;         /* (the ISR wrote meanwhile: the next pass) */
        if (!ok) r->used = 0;                   /* (its start point gone, or the CC's only one) */
        else (void)mv_ramp_end(r, t1, v1, len);
    }
    if (len) mv_ramp_run(b, (now + len - 1u) % len, len, au_ramp_apply, (void *)&au_part[p]);
}
static void auto_play(void)
{
    int32_t m;
    uint32_t p, i;
    if (eng.seq_run != au_run) {                /* started or stopped */
        au_run = eng.seq_run;
        if (!au_run)                            /* STOP: each moved parameter back (6a) */
            for (p = 0; p < 2u; p++)
                for (i = 0; i < 128u; i++)
                    if (au_moved[p][i >> 3] >> (i & 7u) & 1u && MV_CC_PARAM[i] != MV_NONE)
                        mv_param_set(p ? &eng.lower : &eng.patch, MV_CC_PARAM[i], mv_param_get(&au_snap[p], MV_CC_PARAM[i]));
        auto_forget();
        for (i = 0; i < 16u; i++) eng.au_take[0][i] = eng.au_take[1][i] = 0;
        while (mv_engine_point(&eng) >= 0) {}   /* (anything left over from before: dropped) */
        return;
    }
    for (p = 0; p < 2u; p++)                    /* a takeover ends when its track goes round (5a) */
        if (eng.au_take_w[p] != eng.seq.t[p].wraps)
            for (i = 0; i < 16u; i++) eng.au_take[p][i] = 0;
    while ((m = mv_engine_point(&eng)) >= 0) {
        uint32_t cc = (uint32_t)m >> 7 & 127u, v = (uint32_t)m & 127u, id = MV_CC_PARAM[cc];
        p = (uint32_t)m >> 14 & 1u;
        if (eng.au_take[p][cc >> 3] >> (cc & 7u) & 1u || id == MV_NONE) continue;
        au_apply(p, cc, v);                     /* (every point lands: a shaped one too, then ramps from there) */
        (void)mv_ramp_open(&au_rmp[p], cc, (uint32_t)m >> 17, v);   /* (a STEP point: only ends the CC's ramp) */
    }
    i = eng.seq.ver != au_rver;
    au_rver = eng.seq.ver;
    for (p = 0; p < 2u; p++) au_ramps(p, i);
}
#else
static void auto_forget(void) {}
#endif
static void prog_to_engine(uint32_t n)
{
    const uint8_t *pf = mv_prog_perf(&prog, n);
    uint32_t i;
    loom_load(LOOM_P_UP); loom_load(LOOM_P_LO); loom_load(LOOM_P_PF);
    eng.patch = *mv_prog_get(&prog, n);
    eng.lower = *mv_prog_lower(&prog, n);
    for (i = 0; i < MV_PF_N; i++) eng.perf[i] = pf[i];
    auto_forget();                              /* (the sequencer's automation: STOP goes back to this program) */
    mv_engine_gate(&eng, MV_PART_UP, 127u);     /* SEQ GATE open (a clip's next point sets it again) */
    mv_engine_gate(&eng, MV_PART_LO, 127u);
}

/* the factory bank question (A1): 1 while it shows (the panel waits; the keys play), and the bank to record */
static int bank_ask;

/* the program transfer (mv_xfer.h, Kris 4 Nov): the computer sends programs into slots, auditions one in the temporary
 * area, or asks for a dump. xfer_t: the last message either way (0 none yet); while one came within XFER_HOLD ms the
 * screen shows the transfer and nothing goes to flash (an erase holds the CPU ~50 ms: the next messages would be
 * lost, USB holds only one) */
#if MV_XFER
#define XFER_HOLD 1500u
static mv_xfer_t xfer = {0, 0, 0xFF, 0, 0, 0, 0, 0, 0};
static uint32_t xfer_t, xfer_slots;             /* xfer_slots: a slot (or a dump) is in this transfer: the screen */
static int xfer_busy(void) { return xfer_t && fm1_ms - xfer_t < XFER_HOLD; }
static void prog_to_engine(uint32_t n);

/* ---- the bank editor's link (Kris 13 Nov: fm1-port/mvance-partB-hardware-sync-proposal-2026-11-13.md, 1b 3a).
 * A page that reads what plays (RQ1 01 00) is linked for LINK_HOLD ms; it renews by reading again (every 20 s).
 * While linked, every change to what plays (the panel, a CC or a program change from MIDI, PRESETS) goes out as a
 * DT1 to 01 00 of exactly the bytes that changed, so the page's copy stays the same as the FM-1's:
 *   link_up / link_lo / link_pf  what the page has (the sound as last sent to it, or as it last wrote it)
 *   link_report (main loop)      the first region that differs from the engine: one DT1 from its first changed byte
 *                                to its last, a pass (the upper patch 01 00 40.., the lower 01 00 42.., the 16
 *                                performance bytes 01 00 70..: the addresses the page writes with, mv_xfer.h; and
 *                                the settings 01 00 72.., REVERB and OUT GAIN: Kris 19 Dec 2026, F2; from 29 Dec the
 *                                arp, PATCH VELO, TEMPO and CLICK too. The page reads those itself, RQ1 01 00 72, so a
 *                                new link counts it as having them as they are)
 * Not linked (no page, or it went quiet): one test a pass, nothing sent, the CCs as always. Nothing kept in flash, no
 * panel setting: a DAW that never reads what plays never sees these messages */
#define LINK_HOLD 30000u                        /* ms after the last read of what plays: the link lapses */
static uint32_t link_t;                         /* fm1_ms of that read (0: not linked) */
static uint8_t link_up[MV_PATCH_BYTES], link_lo[MV_PATCH_BYTES], link_pf[MV_PROG_PERF], link_st[MV_XF_SET_N];
static uint32_t set_dirty;                      /* the page wrote the settings (area 72): the main loop keeps them */
static void link_sync(void)                     /* the page has what plays now */
{
    uint32_t i;
    for (i = 0; i < MV_PATCH_BYTES; i++) { link_up[i] = eng.patch.b[i]; link_lo[i] = eng.lower.b[i]; }
    for (i = 0; i < MV_PROG_PERF; i++) link_pf[i] = eng.perf[i];
    mv_xfer_settings(&eng, link_st);
}
/* the page wrote what plays (DT1 01 00, body: the bytes between F0 and F7): it has the bytes it wrote, as the engine
 * took them (in range). Only those: a change of the panel's not reported yet stays to report */
static void link_took(const uint8_t *body, uint32_t n)
{
    uint32_t area = body[7], off = body[8], len = n - 10u, i;
    if (area >= 0x40u && area <= 0x43u) {       /* a patch: upper 40 / 41, lower 42 / 43 (bytes 128.. on the odd one) */
        uint8_t *have = area < 0x42u ? link_up : link_lo;
        const uint8_t *now = area < 0x42u ? eng.patch.b : eng.lower.b;
        for (i = (area & 1u) * 128u + off; i < MV_PATCH_BYTES && len; i++, len--) have[i] = now[i];
    } else if (area == MV_XF_AREA_EXT) {
        for (i = off; i < MV_PROG_PERF && len; i++, len--) link_pf[i] = eng.perf[i];
    } else if (area == MV_XF_AREA_SET) {        /* the settings, as the engine took them */
        uint8_t st[MV_XF_SET_N];
        mv_xfer_settings(&eng, st);
        for (i = off; i < MV_XF_SET_N && len; i++, len--) link_st[i] = st[i];
    } else if (area == 0x00u) {                 /* common: the name (the upper's 0..15), KEY MODE, SPLIT, BALANCE */
        for (i = off; i < off + len; i++) {
            if (i < 16u) link_up[i] = eng.patch.b[i];
            else if (i == 0x10u) link_pf[MV_PF_MODE] = eng.perf[MV_PF_MODE];
            else if (i == 0x11u) link_pf[MV_PF_SPLIT] = eng.perf[MV_PF_SPLIT];
            else if (i == 0x13u) link_pf[MV_PF_BAL] = eng.perf[MV_PF_BAL];
        }
    }
}
static void link_open(void)                     /* (the dump that follows brings the page up to date) */
{
#if MV_SEQX
    if (!link_t) mv_seqx_link(&seqx, &eng);     /* a new link: the tracks as they are (only a change is reported; a
                                                   renewal keeps a change still to report) */
#endif
    link_t = fm1_ms | 1u;                       /* (never 0: 0 is "not linked") */
    link_sync();
}
/* one DT1 for the changed bytes of the first region that differs, if any; the page then has them */
static void link_report(void)
{
    static const struct { uint8_t area; uint8_t *have; uint32_t n; } R[4] = {
        {0x40u, link_up, MV_PATCH_BYTES}, {0x42u, link_lo, MV_PATCH_BYTES}, {MV_XF_AREA_EXT, link_pf, MV_PROG_PERF},
        {MV_XF_AREA_SET, link_st, MV_XF_SET_N}};
    static uint8_t msg[MV_XF_MSG_MAX], now[MV_PATCH_BYTES];
    uint32_t k, i, lo, hi;
    if (fm1_ms - link_t >= LINK_HOLD) { link_t = 0; return; }   /* the page went quiet: unlinked */
    for (k = 0; k < 4u; k++) {
        if (k == 3u) mv_xfer_settings(&eng, now);   /* the settings (MV_XF_ST_*) */
        else for (i = 0; i < R[k].n; i++)            /* the region as it is (perf is volatile: read once, here) */
            now[i] = k == 0u ? eng.patch.b[i] : k == 1u ? eng.lower.b[i] : eng.perf[i];
        for (lo = 0; lo < R[k].n && now[lo] == R[k].have[lo]; lo++) {}
        if (lo == R[k].n) continue;             /* this region: the same */
        for (hi = R[k].n - 1u; now[hi] == R[k].have[hi]; hi--) {}
        /* address 01 00 aa oo: a patch byte i is area 40 + i / 128, offset i % 128 (as a whole patch's DT1 runs on) */
        i = xf_dt1(msg, (uint32_t)A_TEMP << 24 | (uint32_t)(R[k].area + (lo >> 7)) << 8 | (lo & 0x7Fu), now + lo,
                   hi - lo + 1u);
        if (sysex_send(msg, i)) { link_t = 0; return; }   /* the computer stopped reading: unlinked */
        for (i = lo; i <= hi; i++) R[k].have[i] = now[i];
        return;                                 /* one message a pass (as a dump) */
    }
}
static void app_sysex(const uint8_t *p, uint32_t n)   /* platform_poll: main loop */
{
    uint32_t r;
    if (p[0] == 0x7Eu) {                        /* who is there (the library page asks first): the identity reply */
        static uint8_t id[MV_XF_IDENT_LEN];
        uint32_t len = mv_xfer_ident(p, n, APP_VER, id, sizeof id);
        if (len) (void)sysex_send(id, len);
        return;
    }
#if MV_SEQX
    r = mv_seqx_rx(&seqx, &clips, &eng, p, n);  /* the sequencer's area 04 first (mv_seqx.h) */
    if (r != MV_SX_NONE) {
        /* a write or a read of the tracks: no transfer screen (as an audition), but the flash waits while it lasts
         * (an erase would stall ~50 ms and lose the next message). A track loaded: its LENGTH kept (a setting) */
        if (r != MV_SX_BAD) xfer_t = fm1_ms;
        if (r == MV_SX_TRACK && mv_seqx_poll(&seqx, &clips, &eng)) seqx_dirty = 1;
        return;
    }
#endif
    r = mv_xfer_rx(&xfer, &prog, &eng, p, n);
    if (r & MV_XF_SET) {                        /* the settings written (area 72): heard now, kept in flash as a
                                                   panel change is (the main loop); a linked page has what it wrote */
        set_dirty = 1;
        ui.pvelo = eng.pvelo;                   /* (the KEYS page's copy, which any later setting puts in the engine) */
        if (link_t) link_took(p, n);
        return;
    }
    if (!(r & (MV_XF_SLOT | MV_XF_TEMP | MV_XF_REQ))) return;   /* (not ours, or refused: nothing changed) */
    if (!xfer_busy()) {                         /* a new transfer: its counts from here */
        xfer.rx_n = (uint16_t)(r & MV_XF_REQ ? 0u : 1u);
        if (!(r & MV_XF_REQ)) xfer.tx_n = 0;
        xfer_slots = 0;
    }
    xfer_t = fm1_ms;
    /* the transfer screen: a slot written or read. An audition alone keeps the screen as it is, and so does a read of
     * what plays (Kris 13 Nov, Part B 3a: the bank editor's link reads it every 20 s; it must not flash the screen) */
    if ((r & MV_XF_SLOT) || ((r & MV_XF_REQ) && !xfer.dump_temp && !xfer.dump_set)) xfer_slots = 1;
    if ((r & MV_XF_REQ) && xfer.dump_temp) link_open();   /* a read of what plays: the page links (or renews) */
    if ((r & MV_XF_TEMP) && link_t) link_took(p, n);   /* the page wrote what plays: it has those bytes (no echo) */
    if ((r & MV_XF_SLOT) && xfer.last_slot == ui.cur) prog_to_engine(ui.cur);   /* the program playing: heard now */
}
#else
static int xfer_busy(void) { return 0; }        /* MV_XFER 0: no transfer ever holds the flash back */
#endif
static uint32_t seqf_dirty;                     /* the settings (LENGTH converted to bars, 7 Nov) to save */
static uint32_t bank_dirty;                     /* the settings (the bank's id) to save: the main loop's dirty */
static void bank_record(uint32_t id)
{
    set.bank[0] = (uint8_t)id; set.bank[1] = (uint8_t)(id >> 8);
    set.bank[2] = (uint8_t)(id >> 16); set.bank[3] = (uint8_t)(id >> 24);
    bank_dirty = 1;
}

#if MV_SEQ
/* ---- the programs' sequence links (Kris 16 Dec: step 3 of claude/jt80x0-seq-update-combined-plan-2026-12-16.md;
 * mv_link.h). A program change plans what its links do to the two tracks; the plan is carried out at once when
 * stopped, and while running each track's clip is taken at that track's loop start (Kris 17 Dec). A track with unsaved
 * work is kept until it is SAVEd or CLEARed (Kris 17 Dec). A program SAVE saves its sequences (4b) and its link */
static mv_links_t links MV_POOL;                /* the table (slot 2) */
static mv_link_plan_t lk_plan;                  /* a plan waiting (lk_wait) */
static uint8_t lk_wait, lk_lpend, lk_lpart, lk_lsrc;   /* .. ; a link's LOAD handed to the ISR: its part, the user clip
                                                   (its src and LENGTH set once taken) */
static uint8_t lk_setting;                      /* a load set a track's LENGTH: the main loop keeps the settings */
static uint8_t lk_sv_part[2], lk_sv_clip[2], lk_sv_n, lk_sv_prog, lk_sv_old[2];   /* a program SAVE's clip saves to do */
static uint32_t lk_req;                         /* the LINK page's SAVE (MV_LK_* + 1; 0 none) */

static void lk_trk(mv_link_trk_t t[2])          /* the tracks as the plans see them */
{
    uint32_t part, i;
    for (part = 0; part < 2u; part++) {
        const mv_seq_track_t *T = &eng.seq.t[part];
        t[part].empty = (uint8_t)(!T->rom && !T->n);
        t[part].dirty = T->dirty; t[part].src = T->src; t[part].romid = 0;
        for (i = MV_CLIP_N; T->rom && i < MV_CLIP_ALL; i++)   /* (which P / F clip it plays: by its events) */
            if (mv_clip_factory(i)->ev == T->rom) { t[part].romid = (uint8_t)mv_link_id(i); break; }
    }
}

static void lk_kept_msg(uint32_t kept)          /* tracks (bits) kept: unsaved work (Kris 17 Dec) */
{
    if (kept) {
        mv_ui_message(&ui, kept == 3u ? "BOTH TRACKS NOT SAVED" : kept & 1u ? "UPPER TRACK NOT SAVED"
                                                                 : "LOWER TRACK NOT SAVED",
                      "KEPT", "REC: DISCARD  SAVE: STORE");
        ui.ovl_disc = 1;                        /* (REC while it shows: lk_discard) */
    }
}

static void link_go(const mv_link_t *k, int force);
static void link_discard(void)                  /* the KEPT message's REC (Kris 17 Dec): the tracks given up, this
                                                   program's links loaded (running: at each loop end) */
{
    uint32_t part;
    eng.seq_arm = 0;                            /* (nothing recording on into what goes) */
    for (part = 0; part < 2u; part++) eng.seq.t[part].dirty = 0;
    if (set.prog < MV_LINK_MAXP) link_go(&links.l[set.prog], 1);
}

static void link_go(const mv_link_t *k, int force)   /* a program's links: planned now, carried out (running: each
                                                   track at its loop start). force: SEQ LINK's LOAD (unsaved or not) */
{
    mv_link_trk_t t[2];
    uint32_t part, kept = 0;
    lk_trk(t);
    if (force) t[0].dirty = t[1].dirty = 0;
    mv_link_plan(k, t, &lk_plan);
    for (part = 0; part < 2u; part++) if (lk_plan.act[part] == MV_LA_KEEP) kept |= 1u << part;
    lk_wait = 1;                                /* (TARGET's parts too, when nothing loads) */
    lk_kept_msg(kept);                          /* (until SAVEd or CLEARed) */
}

static void link_pass(void)                     /* the plan carried out (stopped), one track a pass; the SAVE's clips */
{
    uint32_t part, k;
    if (lk_lpend && !eng.seq_load) {            /* a link's LOAD done with */
        if (eng.seq_ldrop) { eng.seq_ldrop = 0; lk_kept_msg(1u << lk_lpart); }   /* (the ISR kept new work instead) */
        else {
            eng.seq.t[lk_lpart].src = lk_lsrc;
            for (k = 0; k < MV_SQ_N; k++) set.seq[k] = eng.seqb[k];   /* (its LENGTH: a setting, kept) */
            lk_setting = 1;
        }
        lk_lpend = 0;
    }
    if (lk_wait && !eng.seq_load) {             /* (Kris 17 Dec: running too, each load at its track's loop start) */
        for (part = 0; part < 2u; part++) {
            if (lk_plan.act[part] == MV_LA_LOAD) {
                const int32_t c = mv_link_clip(lk_plan.id[part]);
                int rc = MV_CLIP_EMPTY;
                eng.seq_lwrap = (uint8_t)(eng.seq_run || eng.seq_live);   /* (before it: the ISR may look at once) */
                if (c >= 0) rc = mv_clip_load(&clips, &eng, (uint32_t)c, part);
                if (rc != MV_CLIP_OK) eng.seq_lwrap = 0;   /* (nothing handed over: seq_load still 0) */
                lk_lpart = (uint8_t)part;
                lk_lsrc = (uint8_t)(c >= 0 && (uint32_t)c < MV_CLIP_N ? (uint32_t)c : MV_SEQ_NOSRC);
                lk_lpend = rc == MV_CLIP_OK;
                lk_plan.act[part] = MV_LA_LEAVE;
                return;                         /* (one load a pass: seq_lbuf is one) */
            }
            if (lk_plan.act[part] == MV_LA_CLEAR) {   /* no pattern: an empty load (running: at its loop end, as a
                                                   clip; recorded into meanwhile: kept, as a clip's) */
                eng.seq_ln = 0; eng.seq_lrom = 0; eng.seq_lroot = MV_SEQ_NOROOT;
                eng.seq_lkind = MV_SEQL_CLIP;
                eng.seq_lwrap = (uint8_t)(eng.seq_run || eng.seq_live);
                lk_lpart = (uint8_t)part; lk_lsrc = MV_SEQ_NOSRC; lk_lpend = 1;
                lk_plan.act[part] = MV_LA_LEAVE;
                eng.seq_load = (uint8_t)(part + 1u);   /* (last: the ISR may take it at once) */
                return;
            }
        }
        eng.seq_bnext = (uint8_t)(0x80u | lk_plan.both);   /* (the ISR: once the last load is taken) */
        lk_wait = 0;
        if (ui.lk_msg == MV_LKM_WAIT) { ui.lk_msg = MV_LKM_LOADED; ui.lk_msg_t = fm1_ms; }
    }
    if (lk_sv_n && clips.pend == MV_CLIP_NONE) {   /* a program SAVE's sequences: one clip SAVE at a time */
        char nm[MV_CLIP_NAME];
        const uint8_t *pn = mv_prog_get(&prog, lk_sv_prog)->b;
        const uint32_t pt = lk_sv_part[0], kk = lk_sv_clip[0];
        int rc;
        for (k = 0; k < MV_CLIP_NAME - 1u; k++) nm[k] = (char)(pn[k] >= 32u && pn[k] <= 125u ? pn[k] : ' ');
        nm[MV_CLIP_NAME - 1u] = pt == MV_PART_LO ? 'L' : 'U';
        rc = mv_clip_save(&clips, &eng, pt, kk, nm);
        if (rc == MV_CLIP_AGAIN || rc == MV_CLIP_BUSY) return;
        if (rc == MV_CLIP_OK) { eng.seq.t[pt].src = (uint8_t)kk; eng.seq.t[pt].dirty = 0; }
        else {                                  /* (no room after all: the link as it was) */
            uint8_t *id = pt == MV_PART_UP ? &links.l[lk_sv_prog].up : &links.l[lk_sv_prog].lo;
            *id = lk_sv_old[0]; links.dirty = 1;
            mv_ui_message(&ui, "SEQUENCE NOT SAVED", "CLIPS FULL", "FREE A CLIP, SAVE AGAIN");
        }
        lk_sv_part[0] = lk_sv_part[1]; lk_sv_clip[0] = lk_sv_clip[1]; lk_sv_old[0] = lk_sv_old[1]; lk_sv_n--;
    }
}

static void link_save(uint32_t to)              /* a program SAVE into slot to: its sequences and its link (4b) */
{
    mv_link_trk_t t[2];
    mv_link_save_t sv;
    uint32_t used = 0, k, part, full = 0;
    if (to >= MV_LINK_MAXP) return;
    for (k = 0; k < MV_CLIP_N; k++) if (clips.dir[k].used) used |= 1u << k;
    lk_trk(t);
    mv_link_save_plan(&links.l[to], t, eng.seq_both, used, &sv);
    lk_sv_n = 0; lk_sv_prog = (uint8_t)to;
    for (part = 0; part < 2u; part++) {
        if (sv.act[part] == MV_LS_SAVE) {
            lk_sv_part[lk_sv_n] = (uint8_t)part; lk_sv_clip[lk_sv_n] = sv.clip[part];
            lk_sv_old[lk_sv_n] = part == MV_PART_UP ? links.l[to].up : links.l[to].lo;
            lk_sv_n++;
        }
        if (sv.act[part] == MV_LS_FULL) full = 1;
    }
    links.l[to] = sv.link; links.dirty = 1;
    if (full) mv_ui_message(&ui, "SEQUENCE NOT SAVED", "CLIPS FULL", "FREE A CLIP, SAVE AGAIN");
}
#endif

/* the program n plays: into the engine (the ISR reads the bytes live), its number kept, sent on MIDI out if asked */
static void prog_select(uint32_t n, int send)
{
    n %= MV_NPROG;
    prog_to_engine(n);                          /* (edits to the one before are dropped, as on the JP) */
#if MV_SEQ
    if (mv_ui_leave_edit(&ui) && (sed.cver != sed_done || sed_wait))   /* (Kris 17 Dec: SEQ EDIT left; an edit not yet
                                                   with the ISR is still the track's: it counts as unsaved) */
        eng.seq.t[sed.part].dirty = 1;
    if (n < MV_LINK_MAXP) link_go(&links.l[n], 0);   /* its sequences (Kris 16 Dec) */
#endif
    ui.cur = (uint8_t)n; set.prog = (uint8_t)n; sel_dirty = 1;
    if (send) midi_send(0xC0u | (set.ch ? set.ch - 1u : 0u), n, 0);
}

#if MV_USB_HOST
/* the USB session ended (the controller unplugged, or USBHOST turned): what it held is let go, its pedal too. The FM-1's own
 * keys, the TRS jack's and Bluetooth's play on. A sequencer running on its clock stops: no pulse would come to move it */
static uint32_t usb_held[4];                    /* notes sounding from USB, a bit each (midi_on has where they went) */
static uint8_t usb_ctl;                         /* what it moved: 1 bend, 2 wheel, 4 pressure, 8 the pedal */
static void usb_gone(void)
{
    uint32_t n;
    if (usb_ctl & 8u) (void)fk_sus_pedal(&sus, 0, sus_release, 0);   /* (first: the notes it held go out too) */
    for (n = 0; n < 128u; n++)
        if ((usb_held[n >> 5] >> (n & 31u) & 1u) && (midi_on[n] & MIDI_ON)) {
            const uint32_t to = (uint32_t)midi_on[n] >> 4 & MV_TO_ROUTE;
            midi_on[n] = 0;
            if (fk_sus_note_off(&sus, n, to)) mv_engine_note_to(&eng, n, 0, to);   /* (another port's pedal still holds) */
        }
    for (n = 0; n < 4u; n++) usb_held[n] = 0;
    if (usb_ctl & 1u) eng.bend14 = 0;
    if (usb_ctl & 2u) eng.wheel = 0;
    if (usb_ctl & 4u) ctl_from(1u, 0);
    usb_ctl = 0;
    if (clk_src == 1u) {
        clk_bpm = 0; clk_run = 0; clk_qi = clk_qn = clk_qsum = 0; clk_seen = 0; clk_n = 0; clk_src = 0;
        if (eng.seq_ext) { eng.seq_run = 0; eng.seq_arm = 0; eng.seq_ext = 0; }
    }
}
static void usb_service(void)                   /* what happened at the port, for USBHOST */
{
    const int m = plat_usb_host_msg();
    if (m == USBH_MSG_NOMIDI || m == USBH_MSG_LOW) usb_bad = 1;
    else if (m != USBH_MSG_NONE) usb_bad = 0;
}
static void usb_note(uint32_t note, int src, int on)   /* a MIDI note sounds, or no longer does */
{
    const uint32_t bit = 1u << (note & 31u);
    if (on && src == 1) usb_held[note >> 5 & 3u] |= bit; else usb_held[note >> 5 & 3u] &= ~bit;
}
#else
#define usb_note(note, src, on) ((void)0)
#endif
static void midi_in(void)
{
    uint8_t st, d1, d2;
    int src;
    while ((src = midi_get(&st, &d1, &d2)) != 0) {   /* 1 USB, 2 the TRS jack, 3 Bluetooth */
        uint32_t ty = st & 0xF0u;
        if (st >= 0xF8u && st <= 0xFCu && st != 0xF9u) {
            if (!mv_ui_clock_port(&ui, (uint32_t)src))
                continue;                       /* CLOCK IN (Kris 14 Dec; OFF was CLOCK INT, 7 Nov 2a): clock and START
                                                   / CONT / STOP ignored when OFF, or from a port it doesn't name */
            if (ui.clkin == MV_CLK_AUTO && clk_src && (uint32_t)src != clk_src && fm1_ms - clk_rt_t < 2000u)
                continue;                       /* AUTO: the first port's clock holds; another's waits until it has
                                                   been quiet 2 s (as long as the tempo is kept: below) */
            clk_src = (uint32_t)src;            /* (START before any F8 included: the sequencer's lock is that port's) */
            clk_rt_t = fm1_ms;
        }
        if ((ty == 0x80u || (ty == 0x90u && !d2)) && d1 < 128u && (midi_on[d1] & MIDI_ON) &&
            (midi_on[d1] & 15u) == (st & 15u)) {   /* a note-off for a note sounding: where its note-on went (before
                                                   NOTE IN and the gate, which may have moved since) */
            const uint32_t to = (uint32_t)midi_on[d1] >> 4 & MV_TO_ROUTE;
            midi_on[d1] = 0;
            usb_note(d1, src, 0);
            if (fk_sus_note_off(&sus, d1, to)) mv_engine_note_to(&eng, d1, 0, to);
            continue;
        }
        if (st < 0xF0u && !mv_ui_note_port(&ui, (uint32_t)src))
            continue;                           /* NOTE IN (Kris 14 Dec): notes, CCs, bend, pressure, program change
                                                   from the port it names only (ALL: any) */
        if (st == 0xF8u) {                      /* clock: 24 a quarter note */
            clk_last = fm1_ms; clk_seen = 1;
            if (clk_n % 24u == 0u) {
                if (clk_n) {
                    uint32_t ms = fm1_ms - clk_t0;   /* a quarter's length */
                    if (clk_qn == 4u) clk_qsum -= clk_qwin[clk_qi];   /* full: the oldest quarter drops out */
                    else clk_qn++;
                    clk_qwin[clk_qi] = ms;
                    clk_qsum += ms;
                    clk_qi = (clk_qi + 1u) & 3u;
                    /* BPM over the window (rounded): what DEBUG shows, and nonzero says the clock is coming */
                    clk_bpm = clk_qsum ? (60000u * clk_qn + clk_qsum / 2u) / clk_qsum : 0;
                }
                clk_t0 = fm1_ms;
                clk_beat_ms = fm1_ms;
            }
            clk_n++;
#if MV_SEQ
            if (eng.seq_ext) eng.seq_pulse++;   /* the sequencer's lock: pulses since START */
#endif
            continue;
        }
        if (st == 0xFAu || st == 0xFBu) {       /* START: beat 1, the arp's step 1; both: the sequencer from bar 1,
                                                   held to the pulses (no song position: CONTINUE as START) */
            clk_run = 1;
            if (st == 0xFAu) { clk_n = 0; eng.arp_start = 1; }
#if MV_SEQ
            eng.seq_pulse = 0; eng.seq_ext = 1; eng.seq_run = 1; eng.seq_restart = 1;   /* (the count first) */
#endif
            continue;
        }
#if MV_SEQ
        if (st == 0xFCu) { clk_run = 0; eng.seq_run = 0; eng.seq_arm = 0; eng.seq_ext = 0; continue; }   /* STOP */
#else
        if (st == 0xFCu) { clk_run = 0; continue; }   /* STOP (MV_SEQ 0: no sequencer to stop) */
#endif
        {   /* the channel gate (the JT's PerfRouter): a part listens on its own channel (CH LO / CH UP, or with CH MODE
               GLOBAL the locked LOWER CH / UPPER CH: Kris 14 Dec), or on the global one when that is 0 (OMNI: all);
               OFF: not at all. In SINGLE only UPPER listens. Notes then go where the mode and the split say, within
               the parts that heard them */
            uint32_t ch = st & 15u, to = 0, cu = mv_ui_part_chan(&ui, eng.perf, 0), cl = mv_ui_part_chan(&ui, eng.perf, 1);
            if (!cu) cu = set.ch;
            if (!cl) cl = set.ch;
            if (cu != MV_CH_OFF && (!cu || cu - 1u == ch)) to |= MV_TO_UP;
            if (eng.perf[MV_PF_MODE] != MV_KEY_SINGLE && cl != MV_CH_OFF && (!cl || cl - 1u == ch)) to |= MV_TO_LO;
            if (!to) continue;                  /* not our channel */
            if (ty == 0x90u && d2) {
                if (d1 < 128u) {
                    fk_sus_note_on(&sus, d1); mv_engine_note_to(&eng, d1, d2, to);
                    midi_on[d1] = (uint8_t)(MIDI_ON | to << 4 | ch);   /* (its note-off: above) */
                    usb_note(d1, src, 1);
                }
                midi_src = (uint32_t)src;
                continue;
            }
            if (ty == 0x80u || ty == 0x90u) { if (fk_sus_note_off(&sus, d1, to)) mv_engine_note_to(&eng, d1, 0, to); continue; }
        }
#if MV_USB_HOST
        if (src == 1) usb_ctl |= ty == 0xE0u ? 1u : ty == 0xD0u ? 4u : ty != 0xB0u ? 0u : d1 == 1u ? 2u : d1 == 64u ? 8u : 0u;
#endif
        if (ty == 0xE0u) eng.bend14 = (int32_t)((uint32_t)d2 << 7 | d1) - 8192;   /* pitch bend */
        else if (ty == 0xD0u) ctl_from(1u, d1);  /* channel pressure: the JP's CONTROL (morph) */
        else if (ty == 0xB0u && d1 == 1u) eng.wheel = d2;                            /* mod wheel: LFO2 in */
        else if (ty == 0xB0u && d1 == 64u) (void)fk_sus_pedal(&sus, d2, sus_release, 0);   /* sustain (no JP CC 64) */
        else if (ty == 0xB0u && d1 == MV_SEQ_GATE_CC) {   /* SEQ GATE (Kris 13 Dec, 2c): to the part(s) PANEL edits,
                                                   as the JP CCs below; recorded into an armed track as a point */
            if (eng.perf[MV_PF_MODE] == MV_KEY_SINGLE || ui.panel != MV_UI_LOWER) {
                mv_engine_gate(&eng, MV_PART_UP, d2);
                if (MV_SEQ) (void)mv_engine_knob(&eng, MV_PART_UP, d1, d2);
            }
            if (eng.perf[MV_PF_MODE] != MV_KEY_SINGLE && ui.panel != MV_UI_UPPER) {
                mv_engine_gate(&eng, MV_PART_LO, d2);
                if (MV_SEQ) (void)mv_engine_knob(&eng, MV_PART_LO, d1, d2);
            }
        }
        else if (ty == 0xB0u) {                 /* the JP MODE2 CCs: into the part(s) PANEL edits (not by channel, as the
                                                   JT: one keyboard on one channel can still edit either part) */
            /* (the sequencer, Kris 20 Nov: a CC that moved a part's sound is a knob move to it: recorded into an
             * armed track, else it takes the CC over from the playback until bar 1) */
            if (eng.perf[MV_PF_MODE] == MV_KEY_SINGLE || ui.panel != MV_UI_LOWER)
                if (mv_cc_apply(&eng.patch, d1, d2) >= 0 && MV_SEQ) (void)mv_engine_knob(&eng, MV_PART_UP, d1, d2);
            if (eng.perf[MV_PF_MODE] != MV_KEY_SINGLE && ui.panel != MV_UI_UPPER)
                if (mv_cc_apply(&eng.lower, d1, d2) >= 0 && MV_SEQ) (void)mv_engine_knob(&eng, MV_PART_LO, d1, d2);
        }
        else if (ty == 0xC0u) prog_req = d1 % MV_NPROG;   /* program change: the main loop selects it (0 = 1) */
    }
#if MV_USB_HOST
    if (plat_usb_lost()) usb_gone();            /* (after its last messages) */
#endif
}
static void app_idle(void)
{
    if (idle_ok) midi_in();
}

#if MV_UI_KIT
#include "mv_kui.c"                            /* M-vance's screens on the kit (they read the state above) */
#endif

#if BOARD_SMK37
/* ---- the SMK-37's faders (Kris 28 Nov, M-vance #6; mv_fader.h): FADER BANK steps the bank (every fader lets go);
 * a fader moved edits its parameter as a knob would, once it has picked the value up. Their card shows 1.5 s
 * (mv_kui.c). pressed: the buttons pressed this pass. Returns MV_UI_SETTING when a kept setting moved */
static uint32_t faders_poll(uint32_t pressed, uint32_t out_ch)
{
    uint32_t f, r = 0;
    if (pressed >> BTN_FADER_BANK & 1u) {
        ui.fbank = (uint8_t)((ui.fbank + 1u) % MV_FD_NB);
        mv_fader_drop(&fdr);
#if MV_UI_KIT
        mv_kui_fader_moved();
#endif
        r |= MV_UI_SETTING;
    }
    for (f = 0; f < 4u; f++) {
        const uint32_t pos = fm1_in.fader[f], first = fdr.pos[f] == 0xFFu, p = mv_ui_fd_param(&ui, f);
        if (pos == fdr.pos[f]) continue;
        if (p == 0xFFFFu) { fdr.pos[f] = (uint8_t)pos; continue; }   /* (assigned to nothing) */
        if (mv_fader_step(&fdr, f, pos, mv_ui_get127(&eng, p))) {
            r |= mv_ui_set127(&ui, &eng, p, pos, &set.ch, out_ch);
            mv_fader_did(&fdr, f, mv_ui_get127(&eng, p));
        }
#if MV_UI_KIT
        if (!first) mv_kui_fader_moved();       /* (the first reading at power-up: no card) */
#else
        (void)first;
#endif
    }
    return r;
}
#endif

/* ---- the fm1-dock module (dock/, DINGHY_DOCK; Kris 12 Nov): the host runs its own main loop and calls the app once
 * a pass (draw()), so app_main is entered again and again: its state (MV_KEEP) is static, its start-up runs once,
 * and its loop body is one pass (a `continue` still ends the pass, as before). The standalone build is unchanged:
 * locals, start-up, then for (;;). */
#if MV_APP_STEP
#define MV_KEEP static
static int dock_full;                           /* the host's picker closed over us (draw(full)): everything again */
static int app_started;                         /* app_main's start-up has run (fm1-base clears it at a start: app/app.c) */
#else
#define MV_KEEP
#endif

/* the settings the engine holds, into the record for the flash (a panel change; a write to area 72) */
static void set_from_engine(void)
{
    uint32_t k;
    for (k = 0; k < MV_RV_N; k++) set.rv[k] = LOOM_RV(k);
    for (k = 0; k < MV_ARP_N; k++) set.arp[k] = eng.arpb[k];
    set.arpsync = eng.arpsync;
    set.tempo = LOOM_TEMPO();
    set.outg = (uint8_t)(eng.outg + 1u);        /* (stored + 1) */
    for (k = 0; k < MV_CK_N; k++)               /* CLICK (SEQ 4/4; GDEPTH kept as 127 - it) */
        set.ck[k] = (uint8_t)(k == MV_CK_GDEPTH ? 127u - eng.ckb[k] : eng.ckb[k]);
}

static void app_main(void)
{
    MV_KEEP uint32_t prev = 0, k, t_change = 0, dirty = 0, r_oct = 0;
#if MV_DEBUG
    MV_KEEP uint32_t cpu_t = 0, cpu_slot[12] = {0}, cpu_i = 0;
#endif
    MV_KEEP int dbg_all = 0;                            /* the DEBUG page (or the roll) was just entered: all its rows drawn */
#if !MV_DEBUG && !MV_SEQ
    (void)dbg_all;                              /* (its readers, DEBUG and the roll, not in this build) */
#endif
#if MV_XFER
    MV_KEEP int xfer_shown = 0;                 /* the transfer screen is up (mv_home.c home_xfer) */
    MV_KEEP uint32_t xfer_key = 0;              /* what it shows */
#endif
    MV_KEEP uint32_t prog_drawn = ~0u, r_prog = 0;   /* the home screen's program line; a SAVE to do */
    MV_KEEP uint32_t knobs_drawn = ~0u, voices_drawn = ~0u, scope_t = 0;   /* the home screen's parts: what they show */
    MV_KEEP int scope_live = 1;                 /* the scope showed a signal: refresh it (else drawn flat once) */
    MV_KEEP uint8_t held[27] = {0};             /* the note each key plays */
    MV_KEEP uint32_t held_ch[27] = {0};         /* and the channels it went out on, KEY_LOCAL (key_on) */
#if BOARD_SMK37
    static const uint8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};   /* white key -> key */
    uint8_t pad_note[16] = {0}, ext_note[FM1_NKEY] = {0};
    uint32_t pad_ch[16] = {0}, ext_ch[FM1_NKEY] = {0};   /* (their channels out, as held_ch) */
    smk_pw_t wheel = {0};
    smk_mw_t mwheel = {0};                      /* the mod wheel (smk_wheel.h) */
    smk_pad_events = 1;                         /* the pads as events (smk_pad_take): they play here, lit while they sound */
#endif
#if MV_APP_STEP
    if (app_started) goto pass;                 /* the start-up below: the first call only */
    app_started = 1;
#endif
    mv_engine_init(&eng);                       /* (before the ISR renders a note: nothing is queued yet) */
    {
        int bad = (settings_load(&set, sizeof set) && SET_LOAD_OLD()) || (int8_t)set.oct < -2 ||
                  (int8_t)set.oct > 2 || set.ch > 16u;   /* (a record from before KEYS: its own size, KEYS all 0) */
        if (bad) set.oct = 0, set.ch = 0;
        if (bad || set.touch > 1u || set.vcurve < -5 || set.vcurve > 5 || set.psens < -5 || set.psens > 5 || set.pvelo > 1u)
            set.touch = 0, set.vcurve = 0, set.psens = 0, set.pvelo = 0;   /* KEYS: OFF, 0, 0, OFF */
        fk_touch_set(set.vcurve, set.psens);
        fk_touch_enable(set.touch);
        eng.pvelo = set.pvelo;
        if (bad || (!set.ck[MV_CK_MODE] && !set.ck[MV_CK_LEVEL] && !set.ck[MV_CK_COUNT])) {
            for (k = 0; k < MV_CK_N; k++) set.ck[k] = MV_CK_DEF[k];   /* CLICK: its defaults (a record from before) */
            set.ck[MV_CK_GDEPTH] = (uint8_t)(127u - MV_CK_DEF[MV_CK_GDEPTH]);   /* (kept inverted) */
        }
        for (k = 0; k < MV_CK_N; k++) {         /* .. each held in range (GDEPTH: kept as 127 - it) */
            uint32_t v = set.ck[k];
            if (k == MV_CK_GDEPTH) v = v <= 127u ? 127u - v : 256u;
            if (v < MV_CK_MIN[k] || v > MV_CK_MAX[k]) v = MV_CK_DEF[k];
            eng.ckb[k] = (uint8_t)v;
        }
#if BOARD_SMK37
        if (bad || set.fbank >= MV_FD_NB) set.fbank = 0;   /* FADERS: bank PERF, and a fader that edits nothing
                                                   known back to its default */
        for (k = 0; k < MV_FD_NB * 4u; k++) if (bad || !mv_ui_fd_code_ok(set.fad[k])) set.fad[k] = 0;
        mv_fader_init(&fdr);
#endif
        for (k = 0; k < MV_RV_N; k++) {         /* the reverb's settings to the engine: defaults (off) when the load
                                                   failed, each held in range */
            if (bad || set.rv[k] > (k == MV_RV_FREEZE ? 1u : 127u)) set.rv[k] = 0;
            eng.rvb[k] = set.rv[k];
        }
        for (k = 0; k < MV_ARP_N; k++) {        /* the arp's: its defaults (off, UP, 1/16 ..) likewise */
            if (bad || set.arp[k] < MV_ARP_MIN[k] || set.arp[k] > MV_ARP_MAX[k]) set.arp[k] = MV_ARP_DEF[k];
            eng.arpb[k] = set.arp[k];
        }
        if (bad || set.arpsync > 1u) set.arpsync = 0;   /* ARP SYNC: KEY */
        eng.arpsync = set.arpsync;
        if (bad || set.tempo < 40u || set.tempo > 240u) set.tempo = 120;
        eng.tempo = set.tempo;
        if (!bad && (set.midi & MV_MIDI_CLKINT)) set.clkin = MV_CLK_OFF;   /* (a record from before 14 Dec: CLOCK INT,
                                                   kept since as CLOCK IN OFF; MIDI_KEPT drops the old bit) */
        if (bad || set.chmode > MV_CHM_GLOBAL) set.chmode = MV_CHM_PERF;
        if (bad || !set.chup || set.chup > MV_CH_OFF) set.chup = MV_CH_DEF_UP;   /* (0: never set, a record from before) */
        if (bad || !set.chlo || set.chlo > MV_CH_OFF) set.chlo = MV_CH_DEF_LO;
        if (bad || set.notein >= MV_IN_N) set.notein = MV_IN_ALL;
        if (bad || set.clkin >= MV_CLK_N) set.clkin = MV_CLK_AUTO;
        if (bad || !set.outg || set.outg > MV_OUTG_N) set.outg = (uint8_t)(OUTG_DEF + 1u);   /* OUT GAIN (stored + 1) */
        eng.outg = (uint8_t)(set.outg - 1u);
        if (bad || set.pgmem > 1u) set.pgmem = 0;   /* LAST PG: OFF */
        set.midi = bad ? 0u : (uint8_t)(set.midi & MIDI_KEPT);   /* the MIDI page: LOCAL ON always (a record saved
                                                   before 8 Nov may hold LOCAL OFF), unknown bits dropped */
        if (!bad && set.seqf != SEQF_BARS && set.seq[MV_SQ_LENUP]) {   /* LENGTH codes 1..4 -> 1 / 2 / 4 / 8 bars */
            for (k = MV_SQ_LENUP; k <= MV_SQ_LENLO; k++)
                if (set.seq[k] >= 1u && set.seq[k] <= 4u) set.seq[k] = (uint8_t)(1u << (set.seq[k] - 1u));
            seqf_dirty = 1;                     /* (saved by the main loop, as the bank's id) */
        }
        if (set.seqf != SEQF_BARS) { set.seqf = SEQF_BARS; seqf_dirty = 1; }
        for (k = 0; k < MV_SQ_N; k++) {         /* the sequencer's: its defaults (2 bars, 1/16) for a record from
                                                   before it (no LENGTH there: 0) or out of range */
            if (bad || !set.seq[MV_SQ_LENUP] || set.seq[k] < MV_SQ_MIN[k] || set.seq[k] > MV_SQ_MAX[k]) set.seq[k] = MV_SQ_DEF[k];
            eng.seqb[k] = set.seq[k];
        }
    }

    mv_prog_load(&prog);                        /* the programs: flash, or the factory set where none is saved */
    {   /* the factory bank (A1, Kris 3 Nov): the programs saved belong to the bank of the firmware that saved them.
         * A firmware with another bank asks (SAVE: load it, HOME: keep them); with nothing saved the new bank plays
         * already and is just recorded. Once a boot: a 32 KB hash */
        uint32_t id = mv_prog_factory_id(), was = set.bank[0] | (uint32_t)set.bank[1] << 8 |
                                                  (uint32_t)set.bank[2] << 16 | (uint32_t)set.bank[3] << 24;
        int saved = mv_prog_saved(&prog);
#ifdef DINGHY_HOST
        if (getenv("MV_HOST_BANK_ASK")) { was = id ^ 1u; saved = 1; }   /* host only: as after a flash with a new bank */
#endif
        if (id != was) {
            if (saved) bank_ask = 1;            /* asked on the screen; the main loop takes the answer */
            else bank_record(id);
        }
    }
    if (set.prog >= MV_NPROG) set.prog = 0;
    prog_to_engine(set.prog);                   /* the program last played (the ISR reads the bytes live) */
    mv_ui_init(&ui, &prog);
    ui.midi = set.midi;                         /* the MIDI page's settings (loaded above) */
    ui.chmode = set.chmode; ui.chlo = set.chlo; ui.chup = set.chup;   /* MIDI 1/2, 2/2 (above) */
    ui.notein = set.notein; ui.clkin = set.clkin;
    ui.touch = set.touch; ui.vcurve = set.vcurve; ui.psens = set.psens; ui.pvelo = set.pvelo;   /* KEYS (above) */
    ui.pgmem = (uint8_t)(set.pgmem & 1u);      /* LAST PG (above) */
#if BOARD_SMK37
    ui.fbank = set.fbank;                       /* FADERS (above) */
    for (k = 0; k < MV_FD_NB * 4u; k++) ui.fad[k] = set.fad[k];
#endif
    fk_ble_enable(!(ui.midi & MV_MIDI_BTOFF));  /* BLUETOOTH ON (a record from before: ON): the radio calibrates (~0.5 s;
                                                   the first second silent) and advertises */
#if MV_SEQ
    mv_clip_init(&clips);                       /* the clips' directory (flash slots 1 and 3: 8 sector reads) */
    (void)mv_clip_migrate(&clips);              /* clips from before 16 Dec packed (once; nothing sounds yet) */
#if MV_SEQX
    mv_seqx_init(&seqx);
#endif
    mv_ui_set_clips(&ui, &clips);
    mv_ui_set_sed(&ui, &sed);
    mv_roll_init(&roll);
    mv_link_init(&links, MV_NPROG);             /* the programs' sequence links (slot 2; never written: the factory's) */
    mv_ui_set_links(&ui, &links);
    if (set.prog < MV_LINK_MAXP) link_go(&links.l[set.prog], 0);   /* the program last played: its sequences ready */
#endif
    ui.cur = set.prog;
#ifdef DINGHY_HOST
    {   /* host only: MV_DUMP_PAGES=file writes the panel's pages as JSON and stops (tools/gen_cheatsheet.py) */
        const char *dump = getenv("MV_DUMP_PAGES");
        if (dump) { mv_ui_dump(dump, &eng); exit(0); }
    }
#endif
    palette_set(1);                             /* the family's AMBER (gfx.c): the panel's labels, values, rules */
#if MV_UI_KIT
    ui.theme = (uint8_t)(set.theme < KIT_NTHEME ? set.theme : 0u);   /* GLOBAL 2/2, as kept (out of range: AMBER) */
    ui.colour = (uint8_t)(set.colour & 1u);
    mv_kui_full();                              /* (drawn by the first pass) */
#else
    lcd_fill(0, 0, 240, 240, C_BLACK);
    home_header();
#endif

#if MV_APP_STEP
pass:
    if (dock_full) {                            /* back from the host's picker: the screen as on a page change */
        dock_full = 0;
#if MV_UI_KIT
        mv_kui_full();
#else
        lcd_fill(0, 0, 240, 240, C_BLACK);
        dbg_all = 1;
        if (mv_ui_home(&ui)) { home_header(); prog_drawn = ~0u; knobs_drawn = ~0u; voices_drawn = ~0u; scope_live = 1; }
        else ui.redraw = 1;
#endif
    }
    do {                                        /* one pass (draw()) */
#else
    for (;;) {
#endif
        uint32_t keys, down, up, rel, b, lit = 0, out_ch = set.ch ? set.ch - 1u : 0u, st;
        int32_t oct = (int8_t)set.oct, e;
        uint32_t base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        platform_poll();

        fk_touch_poll();                        /* GLO > KEYS TOUCH ON: the keys' velocity and pressure (fm1-kit fk_touch) */
        keys = fk_touch_keys();                 /* bit k: key k (0 = F3 .. 26 = G5); TOUCH OFF: fm1_in.notes */
        down = keys & ~prev;
        up = prev & ~keys;
        prev = keys;
        for (k = 0; k < 27u; k++) {                 /* (a key stops the note it started: the octave may change meanwhile) */
#if BOARD_SMK37
            uint32_t vel = fm1_in.key_vel[SMK_KEY_F3 + k];   /* the SMK's keys feel the velocity */
#else
            uint32_t vel = down >> k & 1u ? fk_touch_vel(k) : 100u;   /* (TOUCH OFF: 100, as ever) */
#endif
            if ((down >> k & 1u) && mv_ui_split_learn(&ui)) {   /* PERFORM's SPLIT just touched: the key IS the split */
                eng.perf[MV_PF_SPLIT] = (uint8_t)(base + k);
                mv_ui_learned(&ui);                 /* (one key: the next ones play) */
                held[k] = 0xFF;                     /* (it plays nothing: its key up sends nothing) */
                continue;
            }
#if MV_SEQ
            if ((down >> k & 1u) && mv_ui_edit(&ui) && ui.sel_down) {   /* SEQ EDIT, SEL held: a command, no note */
                sed_key_cmd(k);
                ui.sel_used = 1;
                held[k] = 0xFF;                     /* (its key up sends nothing) */
                continue;
            }
#endif
            if (down >> k & 1u) { held[k] = (uint8_t)(base + k); held_ch[k] = key_on(held[k], vel); }
            if ((up >> k & 1u) && held[k] < 128u) key_off(held[k], held_ch[k]);
#if MV_SEQ
            if (mv_ui_edit(&ui) && sed.on) {        /* SEQ EDIT: step entry (the keys still sound) */
                if (down >> k & 1u) mv_sed_key(&sed, held[k], vel, 1);
                if ((up >> k & 1u) && held[k] < 128u) mv_sed_key(&sed, held[k], 0, 0);
            }
#endif
        }
        {   /* the keys' pressure (F3..C5, the hardest-pressed one): CONTROL here, and channel pressure out on the
             * channel(s) the keys play on (LOCAL OFF too: a DAW records it) */
            static uint8_t press_out;
            const uint32_t pr = fk_touch_channel_pressure();   /* (TOUCH OFF: 0) */
            if (pr != press_out) {
                const uint32_t cu = part_ch(MV_PART_UP), cl = part_ch(MV_PART_LO);
                press_out = (uint8_t)pr;
                ctl_from(0u, pr);
                midi_send(0xD0u | cu, pr, 0);
                if (eng.perf[MV_PF_MODE] != MV_KEY_SINGLE && cl != cu) midi_send(0xD0u | cl, pr, 0);
            }
        }
#if BOARD_SMK37
        while ((e = smk_extkey_take()) >= 0) {  /* the keys left and right of the FM-1's 27: key << 8 | velocity */
            uint32_t key = (uint32_t)e >> 8, vel = (uint32_t)e & 0x7Fu;
            if (key >= FM1_NKEY) continue;
            if (vel) { ext_note[key] = (uint8_t)(base + key - SMK_KEY_F3); ext_ch[key] = key_on(ext_note[key], vel); }
            else if (ext_note[key]) { key_off(ext_note[key], ext_ch[key]); ext_note[key] = 0; }
        }
        while ((e = smk_pad_take()) >= 0) {     /* a pad: hardware pad << 8 | velocity (0 = let go) */
            uint32_t pad = ((uint32_t)e >> 8) & 15u, vel = (uint32_t)e & 0x7Fu;
            uint32_t w = pad < 8u ? pad + 8u : pad - 8u;   /* bottom row = white keys 1-8, top row 9-16 */
            if (vel) { pad_note[pad] = (uint8_t)(base + WHITE[w]); pad_ch[pad] = key_on(pad_note[pad], vel); }
            else if (pad_note[pad]) { key_off(pad_note[pad], pad_ch[pad]); pad_note[pad] = 0; }
        }
        if (fm1_in.frames >= SMK_WHEEL_SETTLE) {   /* the wheels (M-Vsynth2 #15): the bend and the mod wheel (CC 1:
               LFO2 in), played and sent out on the keys' channel(s). Each is written only when it moves, so a bend or
               CC 1 from MIDI in stays until the wheel is touched. Bend out: when its top 7 bits change and at the centre,
               not every count */
            static int32_t pw_last, mw_last;    /* (0: as the engine starts) */
            static uint32_t pw_sent = 8192u;
            const int32_t bd = mv_clamp(smk_pw_bend(&wheel, fm1_in.wheel[0], fm1_ms), -8192, 8191);   /* +-2 st = +-8192,
                                                   the MIDI scale; the patch sets the range */
            const int32_t mw = smk_mw_value(&mwheel, fm1_in.wheel[1]);
            if (bd != pw_last || mw != mw_last) {
                const uint32_t cu = part_ch(MV_PART_UP), cl = part_ch(MV_PART_LO);
                const int two = eng.perf[MV_PF_MODE] != MV_KEY_SINGLE && cl != cu;
                if (bd != pw_last) {
                    const uint32_t o = (uint32_t)(bd + 8192);
                    pw_last = bd;
                    eng.bend14 = bd;
                    if ((o >> 7) != (pw_sent >> 7) || (o == 8192u && pw_sent != 8192u)) {
                        pw_sent = o;
                        midi_send(0xE0u | cu, o & 0x7Fu, o >> 7);
                        if (two) midi_send(0xE0u | cl, o & 0x7Fu, o >> 7);
                    }
                }
                if (mw != mw_last) {
                    mw_last = mw;
                    eng.wheel = (uint32_t)mw;
                    midi_send(0xB0u | cu, 1u, (uint32_t)mw);
                    if (two) midi_send(0xB0u | cl, 1u, (uint32_t)mw);
                }
            }
        }
#endif

        b = fm1_input_edges(&rel);              /* buttons pressed since the last call (bit = button id) */
        r_oct = 0;
        if (bank_ask) {                         /* (the bank question: the octave only, as before) */
            if (b & (1u << BTN_OCT_DOWN) && oct > -2) { set.oct = (uint8_t)(oct - 1); dirty = 1; t_change = fm1_ms; }
            if (b & (1u << BTN_OCT_UP) && oct < 2) { set.oct = (uint8_t)(oct + 1); dirty = 1; t_change = fm1_ms; }
        } else {                                /* the octave, and PART SELECT on the two together (mv_ui.h) */
            r_oct = mv_ui_oct(&ui, &eng, b, rel, &set.oct);
            if (r_oct & MV_UI_SETTING) { dirty = 1; t_change = fm1_ms; }
        }
        if (bank_ask) {                         /* the factory bank question: SAVE loads it, HOME keeps the saved;
                                                   the panel waits (its turns dropped, not kept for later) */
            static const uint8_t ENCS[7] = {ENC_SELECT, ENC_ALGORITHM, ENC_PRESETS, ENC_KNOB1, ENC_KNOB2, ENC_KNOB3,
                                            ENC_KNOB4};   /* (by name: the SMK-37 numbers them otherwise) */
            for (k = 0; k < 7u; k++) (void)fm1_enc_take(ENCS[k]);
            if (b & (1u << BTN_SAVE | 1u << BTN_HOME)) {
                if (b >> BTN_SAVE & 1u) {       /* all 64 now; to flash record by record once nothing sounds */
                    mv_prog_factory_all(&prog);
                    prog_to_engine(ui.cur);
                }
                bank_record(mv_prog_factory_id());
                bank_ask = 0;
#if MV_UI_KIT
                mv_kui_full();
#else
                lcd_fill(0, 0, 240, 240, C_BLACK);   /* home again, all of it */
                home_header();
                prog_drawn = ~0u; knobs_drawn = ~0u; voices_drawn = ~0u; scope_live = 1;
#endif
            }
            b = 0;                              /* (nothing else reaches the panel this pass) */
        }
#if MV_XFER
        if (set_dirty) {                        /* the page wrote settings (area 72): kept in flash */
            set_dirty = 0;
            set_from_engine();
            set.pvelo = eng.pvelo;
            dirty = 1; t_change = fm1_ms;
        }
#endif
        if (bank_dirty || seqf_dirty) { bank_dirty = 0; seqf_dirty = 0; dirty = 1; t_change = fm1_ms; }   /* the
                                                   bank's id, LENGTH's conversion: kept in flash */
        ui.clk_ext = clk_bpm != 0u;             /* SELECT: TEMPO unless a MIDI clock sets the tempo (mv_ui_input) */
        if (!bank_ask) {
            uint32_t r = mv_ui_input(&ui, &eng, b, rel, &set.ch, out_ch) | (r_oct & MV_UI_PAGE);   /* the panel */
#if BOARD_SMK37
            r |= faders_poll(b, out_ch);       /* the faders and FADER BANK (#6) */
#endif
            if (r & MV_UI_PROG) r_prog = 1;     /* (done below, with the programs) */
#if MV_SEQ
            if (r & MV_UI_CLIP) { clip_req = ui.cl_act; ui.cl_act = 0; }   /* (done below) */
#if MV_SEQ
            if (r & MV_UI_LINK) { lk_req = ui.lk_go; ui.lk_go = 0; }
#endif
#endif
            if (r & MV_UI_SETTING) {            /* GLOBAL MIDI CH / TEMPO, REVERB, ARP: kept in flash */
                set_from_engine();              /* REVERB, ARP, TEMPO, OUT GAIN, CLICK */
                for (k = 0; k < MV_SQ_N; k++) set.seq[k] = eng.seqb[k];
                set.midi = (uint8_t)(ui.midi & MIDI_KEPT);   /* MIDI: CLK OUT, BLUETOOTH (LOCAL is not kept) */
                set.chmode = ui.chmode; set.chlo = ui.chlo; set.chup = ui.chup;   /* MIDI 1/2, 2/2 */
                set.notein = ui.notein; set.clkin = ui.clkin;
                fk_ble_enable(!(ui.midi & MV_MIDI_BTOFF));   /* (the first ON holds the main loop ~0.5 s: the radio's
                                                   calibration; after that a switch is at once) */
#if MV_UI_KIT
                set.theme = ui.theme; set.colour = ui.colour;   /* GLOBAL 2/2 */
#endif
                if (ui.touch != set.touch) fk_touch_enable(ui.touch);   /* KEYS (the keys change hands: held ones end) */
                set.touch = ui.touch; set.vcurve = ui.vcurve; set.psens = ui.psens; set.pvelo = ui.pvelo;
                set.pgmem = ui.pgmem;           /* LAST PG */
                fk_touch_set(set.vcurve, set.psens);
                eng.pvelo = set.pvelo;
#if BOARD_SMK37
                set.fbank = ui.fbank;           /* FADERS */
                for (k = 0; k < MV_FD_NB * 4u; k++) set.fad[k] = ui.fad[k];
#endif
                dirty = 1; t_change = fm1_ms;
            }
#if defined(DINGHY_WEBSIM)
            if (wsim_page_moved) { wsim_page_moved = 0; r |= MV_UI_PAGE; }   /* a tile showed its page (sim/mv_tiles.c) */
#endif
            if (r & MV_UI_PAGE) {
#if MV_UI_KIT
                mv_kui_full();                  /* the whole screen in the kit's bands */
#else
                lcd_fill(0, 0, 240, 240, C_BLACK);  /* the whole screen (no footer now: it is the DEBUG page) */
#endif
                dbg_all = 1;
#if !MV_UI_KIT
                if (mv_ui_home(&ui) && !mv_ui_overlay(&ui)) {   /* back home: everything there drawn again */
                    home_header();
                    prog_drawn = ~0u; knobs_drawn = ~0u; voices_drawn = ~0u; scope_live = 1;
                }
#endif
            }
        }
        if ((e = fm1_enc_take(ENC_PRESETS)) != 0) {   /* PRESETS: the programs (wrapping 64 -> 1) */
#if MV_UI_KIT
            mv_kui_prog_turned();               /* (their list shows for 2 s) */
#endif
            prog_select((uint32_t)(((int32_t)ui.cur + e % (int32_t)MV_NPROG + (int32_t)MV_NPROG) % (int32_t)MV_NPROG), 1);
        }
        if (prog_req < MV_NPROG) { prog_select(prog_req, 0); prog_req = 0xFF; }   /* MIDI program change in */
        if (r_prog) {                           /* SAVE on its page: WRITE / SWAP / FACTORY / INIT (in RAM now, to flash
                                                   once nothing sounds) */
            uint32_t to = ui.act_to % MV_NPROG;
            if (ui.act == MV_SV_WRITE) {
                mv_prog_write(&prog, to, LOOM_UP(), LOOM_LO(), LOOM_PF());
#if MV_SEQ
                link_save(to);                  /* its sequences and its link (Kris 16 Dec, 4b) */
#endif
            } else if (ui.act == MV_SV_SWAP) {
                mv_prog_swap(&prog, ui.cur, to);
#if MV_SEQ
                mv_link_swap(&links, ui.cur, to);   /* (the links go with their programs) */
#endif
            } else if (ui.act == MV_SV_FACTORY) {
                mv_prog_factory(&prog, to);
#if MV_SEQ
                mv_link_factory(&links, to);
#endif
                if (to == ui.cur) prog_to_engine(to);
            } else if (ui.act == MV_SV_INIT) {  /* INIT (Kris 3 Dec, A1): the INIT patch into the part(s) being edited
                                                   (the performance bytes kept); EDITED shows, no slot written */
                if (ui.act_to != MV_PART_LO) { loom_load(LOOM_P_UP); mv_patch_init(&eng.patch); }
                if (ui.act_to != MV_PART_UP) { loom_load(LOOM_P_LO); mv_patch_init(&eng.lower); }
            }
            if (ui.act != MV_SV_FACTORY && ui.act != MV_SV_INIT) { ui.cur = (uint8_t)to; set.prog = (uint8_t)to; dirty = 1; t_change = fm1_ms; }
            ui.act = MV_SV_NONE; r_prog = 0; prog_drawn = ~0u;
        }
#if MV_SEQ
        if (clip_req) {                         /* CLIP: LOAD into / SAVE from the selected track */
            uint32_t trk = mv_ui_track(&ui, &eng);
            int rc = clip_req == MV_CL_LOAD + 1u ? mv_clip_load(&clips, &eng, ui.cl_sel, trk)
                                                 : mv_clip_save(&clips, &eng, trk, ui.cl_sel, ui.cl_name);
            if (rc != MV_CLIP_AGAIN) {          /* (again: the next pass) */
                ui.cl_msg = (uint8_t)(rc == MV_CLIP_BUSY ? MV_CLM_BUSY : rc == MV_CLIP_EMPTY ? MV_CLM_EMPTY
                                      : rc == MV_CLIP_RO ? MV_CLM_RO : rc == MV_CLIP_LONG ? MV_CLM_LONG
                                      : rc == MV_CLIP_FULL ? MV_CLM_FULL
                                      : clip_req == MV_CL_LOAD + 1u ? MV_CLM_LOADED : MV_CLM_SAVED);
                ui.cl_msg_t = fm1_ms;
                if (rc == MV_CLIP_OK && clip_req == MV_CL_LOAD + 1u) {   /* its LENGTH: a setting, kept */
                    for (k = 0; k < MV_SQ_N; k++) set.seq[k] = eng.seqb[k];
                    dirty = 1; t_change = fm1_ms;
                }
                if (rc == MV_CLIP_OK)           /* the clip the track came from / was saved to (Kris 16 Dec: a program
                                                   SAVE writes a changed track back there, step 3); a SAVE: unchanged */
                    eng.seq.t[trk].src = (uint8_t)(ui.cl_sel < MV_CLIP_N ? ui.cl_sel : MV_SEQ_NOSRC);
                if (rc == MV_CLIP_OK && clip_req == MV_CL_SAVE + 1u) eng.seq.t[trk].dirty = 0;
                clip_req = 0;
            }
        }
        sed_pass();                             /* SEQ EDIT (after the panel's input: this pass's turns) */
        if (ui.lk_discard) { ui.lk_discard = 0; link_discard(); }
        if (lk_req) {                           /* SEQ LINK's SAVE: STORE the page's links into the program, or LOAD them */
            mv_link_t k;
            k.up = (uint8_t)(ui.lk_up ? mv_link_id(ui.lk_up - 1u) : 0u);
            k.lo = (uint8_t)(ui.lk_lo ? mv_link_id(ui.lk_lo - 1u) : 0u);
            k.tg = ui.lk_tg;
            if (lk_req == MV_LK_STORE + 1u && ui.cur < MV_LINK_MAXP) { links.l[ui.cur] = k; links.dirty = 1; ui.lk_msg = MV_LKM_STORED; }
            else if (lk_req == MV_LK_LOAD + 1u) { link_go(&k, 1); ui.lk_msg = eng.seq_run ? MV_LKM_WAIT : MV_LKM_LOADED; }
            ui.lk_msg_t = fm1_ms;
            lk_req = 0;
        }
        link_pass();                            /* the links carried out; a program SAVE's sequences */
        if (lk_setting) { lk_setting = 0; dirty = 1; t_change = fm1_ms; }
#endif
        (void)e;

        midi_in();
#if MV_USB_HOST
        usb_service();
#endif
#if MV_SEQ
        auto_play();                            /* the sequencer's automation points: applied as CCs */
#endif
        if (clk_bpm && fm1_ms - clk_t0 > 2000u) {   /* the clock has stopped coming: forget its tempo */
            clk_bpm = 0; clk_run = 0;
            clk_qi = clk_qn = clk_qsum = 0;     /* (a clock that comes back starts a new average) */
            clk_n = 0;                          /* .. and a new quarter (Kris 14 Dec: its first F8 measured from the
                                                   old clk_t0 made a quarter of the whole gap, e.g. 39 BPM for 120) */
        }
        if (sel_dirty) { sel_dirty = 0; dirty = 1; t_change = fm1_ms; }   /* the program's number: kept in flash */
#if MV_SEQX
        if (mv_seqx_poll(&seqx, &clips, &eng)) seqx_dirty = 1;   /* a page's track LOAD the ISR was busy for */
        if (seqx_dirty) {                       /* a page wrote a track: its LENGTH is a setting, kept (as LOAD) */
            seqx_dirty = 0;
            for (k = 0; k < MV_SQ_N; k++) set.seq[k] = eng.seqb[k];
            dirty = 1; t_change = fm1_ms;
        }
#endif

        oct = (int8_t)set.oct;
        base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        {   /* the keys (Kris 15 Nov, as M-Vsynth2): lit while pressed or while a voice holds the note (a key, MIDI,
             * the arp, the sequencer); glowing (fm1_led_key_glow, ~1/24) while it rings on in its release, so a key
             * follows its note's envelope */
            uint32_t on[4], rl[4], n;
            mv_engine_lit(&eng, on, rl);
            for (k = 0; k < 27u; k++) {
                n = base + k;
                if ((keys >> k & 1u) || (n < 128u && (on[n >> 5] >> (n & 31u) & 1u))) lit |= 1u << k;
                fm1_led_key(KEY_LED(k), lit >> k & 1u);
                fm1_led_key_glow(KEY_LED(k), !(lit >> k & 1u) && n < 128u && (rl[n >> 5] >> (n & 31u) & 1u));
            }
        }
        fm1_led_key(BTN_OCT_DOWN, oct < 0);
        fm1_led_key(BTN_OCT_UP, oct > 0);
#if MV_SEQ
        {   /* PLAY: the sequencer running, dark for the first 1/8 of each beat (a blink a beat); REC: a track armed,
               blinking with it while it records (Kris 6 Nov, 7a: the MIDI clock shows on DEBUG) */
            uint32_t run = eng.seq_run != 0u, blink = run && eng.seq_live && eng.seq.ticks % MV_SEQ_PPQN < MV_SEQ_PPQN / 8u;
            fm1_led_key(BTN_PLAY, run && !blink);
            fm1_led_key(BTN_REC, eng.seq_arm != 0u && !blink);
        }
#endif
        {   /* the program: edited (the patch differs from its slot: a 248-byte compare) -> *, SAVE lit; lit too while
             * a written program waits for silence to go to flash */
            int edited = mv_prog_edited(&prog, ui.cur, &eng.patch, &eng.lower, eng.perf);
#if MV_SEQ
            fm1_led_key(BTN_SAVE, edited || mv_prog_dirty(&prog) || PAGES[ui.page].btn == BTN_SAVE ||
                                  mv_clip_dirty(&clips) || mv_ui_clip_page(&ui));   /* (CLIP: SAVE does it; one waits) */
#else
            fm1_led_key(BTN_SAVE, edited || mv_prog_dirty(&prog) || PAGES[ui.page].btn == BTN_SAVE);
#endif
#if !MV_UI_KIT
            if (mv_ui_home(&ui) && !bank_ask) {
                const uint8_t *nm = eng.patch.b, *ln = eng.lower.b;
                uint32_t lo = (ui.midi & MV_MIDI_LOCALOFF) != 0u;   /* LOCAL OFF shows on the program line */
                uint32_t mode = eng.perf[MV_PF_MODE], key = ui.cur | (uint32_t)edited << 7 | mode << 8 | lo << 10, i;
                for (i = 0; i < MV_PROG_NAME; i++) key = key * 31u + nm[i];
                if (mode) for (i = 0; i < MV_PROG_NAME; i++) key = key * 31u + ln[i];
                if (mode == MV_KEY_SPLIT) key = key * 31u + eng.perf[MV_PF_SPLIT];
                if (key != prog_drawn) { prog_drawn = key; home_program(ui.cur, nm, edited, mode, ln, eng.perf[MV_PF_SPLIT], (int)lo); }
            }
#endif
        }
        fm1_led_key(BTN_ARP, eng.arpb[MV_ARP_ON] != 0u);   /* the arp on */
        /* the arp's quarter note in samples: the MIDI clock's 4-quarter average while it comes (clk_bpm drops 2 s
         * after it stops), else TEMPO. 32-bit: FS * clk_qsum is at most 44100 * 4 * 2000 = 352.8 M (a quarter
         * over 2 s ends the clock). A divide a pass, main loop only; mv_engine_sync divides only on a change. */
        {   /* the MIDI page (Kris 7 Nov, DAW use; 14 Dec CLOCK IN): CLOCK IN turned to OFF, or to a port other than the
             * one the clock being followed comes from, lets go of it (the sequencer stops if the clock was running it:
             * no pulses would come to move it). AUTO, or that port, keeps following it */
            if ((clk_bpm || eng.seq_ext || clk_seen) && !mv_ui_clock_port(&ui, clk_src)) {
                clk_bpm = 0; clk_run = 0; clk_qi = clk_qn = clk_qsum = 0; clk_seen = 0; clk_n = 0;
                if (eng.seq_ext) { eng.seq_run = 0; eng.seq_arm = 0; eng.seq_ext = 0; }
            }
        }
        {   /* CLK OUT (3a): on, and the FM-1 on its own tempo (CLOCK INT, or no F8 in for 0.5 s): never back to a
             * clock's source. PLAY (the sequencer started from the panel: seq_ext 0) sends START, then beat 1's F8 at
             * the next buffer; stopping sends STOP. (A held arp starts again with the sequencer: seq_block, mv_voice.c) */
            static uint32_t mco_run;
            uint32_t ext = ui.clkin != MV_CLK_OFF && clk_seen && fm1_ms - clk_last < 500u;
            /* a COUNT-IN (Kris 3 Dec): START waits for bar 1. Counting: the ISR's count, or one it
             * is about to start (REC from stopped, armed, COUNT-IN on: the same test as seq_block's) */
            uint32_t count = eng.ck_pre || (eng.seq_run && !eng.seq_live && eng.ckb[MV_CK_COUNT] && !eng.seq_ext &&
                                            (eng.seq_arm & 3u));
            uint32_t live = (ui.midi & MV_MIDI_CLKOUT) && !ext, run = eng.seq_run && !eng.seq_ext && !count;
            mco_live = live;
            if (run != mco_run) {
                mco_run = run;
                if (live && run) mco_sync = 1;  /* START, then beat 1, from the next buffer (mco_block) */
                else if (live) midi_send(0xFCu, 0, 0);   /* STOP */
            }
        }
        eng.arp_beat = clk_bpm && clk_qn ? FS * clk_qsum / (clk_qn * 1000u)
                                         : FS * 60u / (eng.tempo ? eng.tempo : 120u);
        mv_engine_sync(&eng);                   /* LFO1 SYNC: the parts' steps at this beat (a divide only on a change) */
        for (k = 0; k < 8u; k++)                /* the section shown: its button lit */
            fm1_led_key(UI_LED_BTN[k], mv_ui_button(&ui) == UI_LED_BTN[k]);
        if (bank_ask) { fm1_led_key(BTN_SAVE, 1); fm1_led_key(BTN_HOME, 1); }   /* the two answers lit */
#if BOARD_SMK37
        for (k = 0; k < 16u; k++) {             /* a pad glows lilac while its key sounds */
            uint32_t w = k < 8u ? k + 8u : k - 8u, on = lit >> WHITE[w] & 1u;
            padled_set(k, on ? 90 : 4, on ? 60 : 2, on ? 128 : 8);
        }
        padled_flush();                         /* (sends only what changed) */
#endif

        idle_ok = 1;                            /* the drawing below may read MIDI meanwhile (LCD_IDLE) */
        scope_on = mv_ui_home(&ui) && !mv_ui_overlay(&ui);   /* the scope ring: only while HOME shows */
#if MV_XFER
        if (xfer.dump_n) {                      /* a requested dump: one message a pass (keys and MIDI keep going) */
            static uint8_t msg[MV_XF_MSG_MAX];
            uint32_t len = mv_xfer_next(&xfer, &prog, &eng, msg, sizeof msg);
            if (len && sysex_send(msg, len)) xfer.dump_n = 0;   /* the computer stopped reading: the dump ends */
            xfer_t = fm1_ms;
#if MV_SEQX
        } else if (mv_seqx_sending(&seqx)) {    /* a track or clip read (or a link report): one message a pass */
            static uint8_t msg[MV_XF_MSG_MAX];
            uint32_t len = mv_seqx_next(&seqx, &clips, &eng, msg, sizeof msg);
            if (len && sysex_send(msg, len)) seqx.d_on = 0;   /* the computer stopped reading: the read ends */
            if (!seqx.d_headonly) xfer_t = fm1_ms;   /* (a report's two heads do not hold the flash back) */
#endif
        } else if (link_t) {                    /* linked: what changed in what plays, to the page (after a dump) */
            link_report();
#if MV_SEQX
            if (link_t) mv_seqx_report(&seqx, &eng, fm1_ms);   /* .. and the tracks' heads when they change (6a) */
#endif
        }
#if !MV_UI_KIT
        if (xfer_shown && !xfer_busy()) {       /* the transfer is over: the screen as it was */
            xfer_shown = 0;
            lcd_fill(0, 0, 240, 240, C_BLACK);
            if (mv_ui_home(&ui)) { home_header(); prog_drawn = ~0u; knobs_drawn = ~0u; voices_drawn = ~0u; scope_live = 1; }
            else { ui.redraw = 1; dbg_all = 1; }
        }
#endif
#endif
#if MV_UI_KIT
        mv_kui_draw();                          /* the screen in view: what changed on it (mv_kui.c) */
#if MV_XFER
        (void)xfer_shown; (void)xfer_key;       /* (the classic screens' state: unused here) */
#endif
        (void)prog_drawn; (void)knobs_drawn; (void)voices_drawn; (void)scope_t; (void)scope_live; (void)st;
        (void)dbg_all;
#else
        if (bank_ask) {                         /* the factory bank question: drawn once */
            if (bank_ask == 1) { home_bank_ask(); bank_ask = 2; }
#if MV_XFER
        } else if (xfer_slots && xfer_busy()) {   /* a transfer: what it does, and how far */
            uint32_t key = (uint32_t)xfer.rx_n | (uint32_t)xfer.tx_n << 12 | (uint32_t)xfer.last_slot << 24;
            if (!xfer_shown || key != xfer_key) {
                home_xfer(xfer.tx_n != 0u, xfer.tx_n ? xfer.tx_n : xfer.rx_n, xfer.tx_n ? (uint32_t)xfer.dump_pp : xfer.last_slot, !xfer_shown);
                xfer_shown = 1; xfer_key = key;
            }
#endif
        } else if (mv_ui_overlay(&ui)) {        /* PART SELECT / the CLEAR question: over the page (mv_ui.c) */
            mv_ui_overlay_draw(&ui, &eng);
        } else if (mv_ui_home(&ui)) {           /* HOME (mv_home.c): each part redrawn only when it changed */
            int touched = ui.last < 4u && fm1_ms - ui.t_touch < 3000u ? (int)ui.last : -1;   /* white for 3 s */
            if ((st = home_knobs_key(&eng, touched)) != knobs_drawn) { knobs_drawn = st; home_knobs(&eng, touched); }
            if ((st = home_voices_key(&eng)) != voices_drawn) { voices_drawn = st; home_voices(&eng); }
            if (scope_live && fm1_ms - scope_t >= 33u) {   /* the scope: 30 a second while there is a signal */
                scope_t = fm1_ms;
                scope_live = home_scope(scope_ring, scope_w);   /* (silent: drawn flat once, then left) */
            }
            if (!quiet()) scope_live = 1;
        } else {
            mv_ui_draw(&ui, &eng, set.ch);      /* a page: what changed on it */
#if MV_SEQ
            if (mv_ui_roll(&ui)) { mv_roll_draw(&roll, &ui, &eng, dbg_all); dbg_all = 0; }   /* SEQ 2/2: the roll */
#endif
        }
#endif
#if MV_DEBUG
        if (fm1_ms - cpu_t >= 250u && !cpu_clear) {   /* the meter, 4 times a second: the average of the last quarter
                                                         second, and the peak HELD over the last 3 s (12 quarters).
                                                         Run on every page (cheap: it also hands the ISR its reset,
                                                         keeping cpu_sum in range); drawn on DEBUG only */
            uint32_t n = cpu_n, sum = cpu_sum, pk = 0;
            cpu_slot[cpu_i++ % 12u] = cpu_peak;
            for (k = 0; k < 12u; k++) if (cpu_slot[k] > pk) pk = cpu_slot[k];
            cpu_t = fm1_ms;
            cpu_clear = 1;
            {   /* per core, over the same window: CPU1's voice render and CPU0's wait at the join */
                static uint32_t jt0, wt0;
                uint32_t per = n ? n * BUF_US * FM1_TICKS_PER_US / 100u : 1u;
                uint32_t jt = mv_core1_job_ticks(), wt = mv_core1_wait_ticks();
                dbg_c1_pc = (jt - jt0) / per; dbg_wait_pc = (wt - wt0) / per;
                jt0 = jt; wt0 = wt;
            }
#if MV_XFER
            if (mv_ui_debug(&ui) && !xfer_shown) {   /* the DEBUG page (GLO): the rows that changed */
#else
            if (mv_ui_debug(&ui)) {             /* the DEBUG page (GLO): the rows that changed */
#endif
                mv_debug_t d;
                d.avg_us = n ? sum / n / FM1_TICKS_PER_US : 0u;
                d.avg_pc = d.avg_us * 100u / BUF_US;
                d.peak_pc = pk / FM1_TICKS_PER_US * 100u / BUF_US;
                d.act = mv_engine_active(&eng); d.nv = eng.nv;
                d.cores = mv_core1_online() ? 2u : 1u; d.c1_pc = dbg_c1_pc; d.wait_pc = dbg_wait_pc;
                d.oct = oct; d.ch = set.ch; d.src = midi_src; d.bpm = clk_bpm; d.running = clk_run;
#if MV_PROFILE
                {   /* each stage's share of the buffer: ticks over (buffers x ticks per 1 %) */
                    uint32_t per = n ? n * BUF_US * FM1_TICKS_PER_US / 100u : 1u, o = eng.prof_osc, fl = eng.prof_flt;
                    d.prof = 1;
                    d.osc_pc = o / per; d.flt_pc = fl / per; d.etc_pc = sum > o + fl ? (sum - o - fl) / per : 0u;
                }
#else
                d.prof = 0; d.osc_pc = d.flt_pc = d.etc_pc = 0;
#endif
                d.stacks = MV_STACKS;           /* (mv_build.h: a measuring build) */
                {
                    uint32_t k;
                    for (k = 0; k < 4u; k++)
#if MV_STACKS && defined(STK_N)
                        d.stk[k] = stk_used(k);  /* (platform.c: the FM-1's painted stacks) */
#else
                        d.stk[k] = 0;            /* (a computer: none painted) */
#endif
                }
#if MV_UI_KIT
                mv_kui_debug(&d);               /* (the kit draws it with the page) */
#else
                mv_debug_draw(&d, dbg_all);
                dbg_all = 0;
#endif
            }
        }
#endif
        idle_ok = 0;

        if (mv_prog_dirty(&prog) && quiet() && !xfer_busy())   /* a SAVE (or a transfer, once it is over): its blob
                                                   (16 programs) to flash, when silent; one a pass */
            (void)mv_prog_flush(&prog);
#if MV_SEQ
        if (mv_clip_dirty(&clips) && !eng.seq_run && quiet() && !xfer_busy())   /* a clip SAVE: at STOP, when silent
                                                   (an erase, ~50 ms, would stall the sequencer's time otherwise) */
            (void)mv_clip_flush(&clips);
        else if (links.dirty && !eng.seq_run && quiet() && !xfer_busy())   /* the links likewise (one erase) */
            (void)mv_link_flush(&links, MV_NPROG);
#endif
        if (dirty && quiet() && !xfer_busy() && fm1_ms - t_change > 2000u) {   /* 2 s after the change, when silent (an erase stalls the sound) */
            uint8_t was[sizeof set];            /* (only what differs from the flash: every save is an erase. A DAW's
                                                   automation can move a setting and put it back: Kris 29 Dec 2026) */
            if (settings_load(was, sizeof was) || memcmp(was, &set, sizeof was)) settings_save(&set, sizeof set);
            dirty = 0;
        }
#if MV_APP_STEP
    } while (0);
#else
    }
#endif
}

#ifdef DINGHY_DOCK
/* the module switched away (release()): what still waits for silence goes to flash now, or it would be lost (the
 * host clears the module's RAM, and starts it afresh next time) */
static void dock_release(void)
{
    uint32_t i;
    for (i = 0; i < 4u && mv_prog_dirty(&prog); i++)   /* (one record a call; a few tries if the flash refuses) */
        (void)mv_prog_flush(&prog);
    settings_save(&set, sizeof set);            /* (the host keeps it, and writes it when nothing plays) */
}
#endif
#if defined(DINGHY_WEBSIM)
#include "../../sim/mv_tiles.c"                 /* the simulator's tiles: every page at once (Kris 13 Nov) */
#endif
