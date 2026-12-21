#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# M-vance unit tests on this computer (no FM-1, no JieLi toolchain): the patch table and I/O, then each DSP part
# as it is ported. Strict flags: what passes here also has to pass the chip's C compiler.
set -e
cd "$(dirname "$0")/.."
OUT=${OUT:-build/unit}
mkdir -p "$OUT"
CF="-std=c99 -O2 -Wall -Wextra -Werror -pedantic -Ifirmware/src -Ifirmware/gen -Ifirmware/hal"
# the groups (Kris 21 Dec): UNIT_GROUPS="dsp seq app web tools usb" runs only those (tests/run_unit_changed.sh picks
# them from the files changed since the last pass); empty or unset: every test. The generators and mmio_check always run
want() { [ -z "${UNIT_GROUPS:-}" ] || case " $UNIT_GROUPS " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }
echo "unit tests: ${UNIT_GROUPS:-every group}"
python3 tools/gen_params.py
python3 tools/gen_tables.py
python3 tools/patterns/gen_pattern_mids.py >/dev/null   # the PATTERN clips (Kris 13 Dec): mv_pclips.h, the .mid files
python3 tools/patterns/gen_links.py >/dev/null           # the factory sequence links (Kris 16 Dec): mv_flinks.h
git diff --quiet -- firmware/gen/ 2>/dev/null || echo "note: firmware/gen/ changed: commit it"
# the device build's source checks that need no JieLi toolchain (register literals, volatile casts, asm outside
# hal/): caught here first. The ROM-constant check reads the chip's disassembly, so only ./build.sh can run it.
python3 -c "import sys; sys.path.insert(0, 'tools'); import build; e = build.mmio_check(); print(*e, sep='\n'); sys.exit(1 if e else 0)"
echo "mmio_check: ok"
T=""
want dsp && T="$T mv_fixed_test mv_patch_test mv_pitch_test mv_env_test mv_lfo_test mv_jvtri_test mv_lim_test mv_fx_snap_test mv_wtphase_test"
want seq && T="$T mv_arp_test mv_seq_test mv_seq_auto_test mv_sedit_test mv_clip_test mv_link_test mv_pattern_test mv_voice_test"
want app && T="$T mv_fader_test mv_accel_test mv_prog_test mv_prog1_test"
for t in $T; do
    cc $CF -o "$OUT/$t" "tests/$t.c" -lm
    "$OUT/$t"
done
if want seq; then
# the automation's ramps between points (Kris 19 Dec, mv_ramp.h): shapes, ends, the table, a track played
cc $CF -Wdouble-promotion -o "$OUT/mv_ramp_test" tests/mv_ramp_test.c -lm && "$OUT/mv_ramp_test"
fi
if want dsp; then
# the filter's cutoff -> g to the ceiling (Kris 25 Nov: the P1 finding), as the FM-1 and at the VIBE's 48 kHz
cc $CF -o "$OUT/mv_flt_g_test" tests/mv_flt_g_test.c -lm && "$OUT/mv_flt_g_test"
cc $CF -DMV_RATE_RT -o "$OUT/mv_flt_g_test48" tests/mv_flt_g_test.c -lm && "$OUT/mv_flt_g_test48"
# JT-80x0's extra FILTER TYPEs (Kris 2 Dec, mv_fltx.h; float): the SH-101's pitch, range and determinism
cc $CF -Wdouble-promotion -o "$OUT/mv_fltx_test" tests/mv_fltx_test.c -lm && "$OUT/mv_fltx_test"
# SINE (OSC1 7 / OSC2 4, Kris 2 Dec): level and purity of the table read; the wavetables (gen_wt.py checks its levels)
python3 tools/gen_wt.py
cc $CF -o "$OUT/mv_sine_test" tests/mv_sine_test.c -lm && "$OUT/mv_sine_test"
# AJ SAW (OSC1 9, Kris 10 Dec): the Alpha Juno PWM saw against its double reference, DC, aliasing, sync / X-MOD
cc $CF -Wdouble-promotion -o "$OUT/mv_ajsaw_test" tests/mv_ajsaw_test.c -lm && "$OUT/mv_ajsaw_test"
# HYPERSAW (OSC1 10, Kris 11 Dec): the Virus TI's, its tables (tools/gen_hsaw.py) against the law in double, steps,
# block size, level, DC, the 4-point BLEP's aliasing, SUB
python3 tools/gen_hsaw.py
cc $CF -Wdouble-promotion -o "$OUT/mv_hsaw_test" tests/mv_hsaw_test.c -lm && "$OUT/mv_hsaw_test"
# the FEEDBACK OSC (the JP's loop, 7 Dec): the port brief's checks against the JE-8086 figures
cc $CF -o "$OUT/mv_jfbk_test" tests/mv_jfbk_test.c -lm && "$OUT/mv_jfbk_test"
# WT's WARP (Kris 11 Dec, warp stage 2): AMOUNT 0 = the plain reader, each warp's read phase, range, mip level, the picture
cc $CF -Wdouble-promotion -o "$OUT/mv_wtwarp_test" tests/mv_wtwarp_test.c -lm && "$OUT/mv_wtwarp_test"
# the wavetable audition bank (MV_WT_AUD, Kris 7 Dec: wavetables A2; the simulator's editor fills it)
cc $CF -Wdouble-promotion -DMV_WT_AUD=1 -o "$OUT/mv_wt_aud_test" tests/mv_wt_aud_test.c -lm && "$OUT/mv_wt_aud_test"
# the OSC pages' whole-TABLE stack (Kris 8 Dec, 1a / 2b): the frames, where a WT oscillator reads its bank
cc $CF -Wdouble-promotion -DMV_WT_AUD=1 -o "$OUT/mv_wt_view_test" tests/mv_wt_view_test.c -lm && "$OUT/mv_wt_view_test"
# the rate chosen at start (mv_rate.h, the VIBE FM build): 44.1 / 48 kHz in seconds and hertz (Kris 23 Nov 2026)
cc $CF -DMV_RATE_RT -o "$OUT/mv_rate_test" tests/mv_rate_test.c -lm
"$OUT/mv_rate_test"
fi
if want app; then
OUT="$OUT" python3 tests/sustain_test.py       # the sustain pedal, CC 64 (fk_sustain, Kris 25 Nov), through the app
# OCT CTRL (byte 240, Kris 2 Dec): the filter ENV / LFO share, through the app (the host build, its own output prefix)
cc -O2 -Wall -Wno-unused-function -DDINGHY_HOST -DAPP_VER='"dev"' -Ifirmware/hal -Ifirmware/src -Ifirmware/gen \
    -o "$OUT/oct_host" firmware/src/mvance.c firmware/src/mv_dsp.c
"$OUT/oct_host" "$OUT/octctrl" tests/scripts/octctrl.txt >/dev/null && python3 tests/octctrl_test.py "$OUT/octctrl.wav"
python3 tests/xfer_test.py                     # the program transfer (mv_xfer.h) on the host build
python3 tests/panel_lower_test.py              # SINGLE + PANEL SELECT LOWER imports swapped (Kris 28 Nov)
python3 tests/seq_xfer_test.py                 # the tracks and clips over SysEx (mv_seqx.h, Kris 20 Nov) on the host build
python3 tests/seq_auto_host_test.py            # the sequencer's automation: recorded, played, takeover, STOP (Kris 20 Nov)
python3 tests/seq_ramp_host_test.py            # its ramps between points: the shape map, played, takeover, STOP (Kris 19 Dec)
fi
if want web; then
# the patch library page (docs/library.html, Kris 15 Nov): fm1-kit's model, and M-vance's adapter against the firmware's
# factory bank and clamps, the pretend FM-1, and the host build's own dump (xfer_test.py writes it). Needs Node
if command -v node >/dev/null 2>&1; then
    node third_party/fm1-kit/library/test/model_test.js
    node third_party/fm1-kit/web/test/fm1ota_test.mjs .   # the firmware page's installer, and as tools/fm1_install.py
    python3 tools/gen_library_page.py --data "$OUT/library_data.json" >/dev/null
    node tests/library_test.js "$OUT/library_data.json"
    node sim/bank/bank-test.mjs && node sim/bank/link-test.mjs && node sim/bank/generate-test.mjs   # (the SysEx and link code the editor and library use; the bank generator)
    [ -x build/host/mvance-seqx ] || { mkdir -p build/host; cc -O2 -Wno-unused-function -DDINGHY_HOST -DAPP_VER='"seqx"' \
        -Ifirmware/hal -Ifirmware/src -Ifirmware/gen -o build/host/mvance-seqx firmware/src/mvance.c firmware/src/mv_dsp.c; }
    # (above: the host build seq_xfer_test.py makes, when the app group did not run; then no firmware file changed)
    node sim/seq-model-test.mjs build/host/mvance-seqx   # the Sequences panel's SysEx, and against the host build (Kris 20 Nov)
    node sim/seq-midi-test.mjs                    # its MIDI import: the same loops and events as tools/mid2clip.py
    node sim/seq-roll-test.mjs                    # its roll's edit commands (the buttons, S: SLIDE as the FM-1's)
    node sim/seq-auto-test.mjs                    # its automation lane: a line, a point's shape (1-4), the ramps drawn (Kris 19 Dec)
    node sim/seq-panel-start-test.mjs             # the panel's reads one at a time, a new lane editable at once (Kris 19 Dec; needs jsdom, else skipped)
    node sim/mirror-test.mjs build/host/mvance-seqx   # Link FM-1: what it plays, mirrored into the sim (Kris 22 Nov)
    python3 tools/gen_web_params.py >/dev/null && node sim/params-test.mjs   # the JT-80x0 page's panel parameters (Kris 19 Dec)
else
    echo "note: the library tests skipped (no node)"
fi
fi
if want tools; then
python3 tests/mid2clip_test.py                 # the factory clips tool (tools/mid2clip.py): loops, coding
python3 tests/fx_sync_import_test.py           # DELAY / CHORUS SYNC through the three importers (Kris 7 Nov)
python3 tests/jp8x2syx_test.py                # JUP-8000 V .jp8x to JP-8080 SysEx (tools/jp8x2syx.py, Kris 11 Dec)
fi
if want usb; then
# the USB audio output (firmware/src/uac_out.c: integer port of felucca-bsp's, against its float law) and the USB
# descriptors with it (firmware/src/usb.c; -Wno-int-to-pointer-cast: hal/'s register addresses on a 64-bit computer)
cc $CF -D_DEFAULT_SOURCE -Wdouble-promotion -o "$OUT/uac_out_test" tests/uac_out_test.c -lm
"$OUT/uac_out_test"
cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-int-to-pointer-cast -o "$OUT/uac_desc_test" tests/uac_desc_test.c
"$OUT/uac_desc_test"
# the received-SysEx ring (usb.c FELUCCA_SX_FRAMES, Kris 13 Dec): the app's 4 frames, and the update loader's 1
for F in 4u 1u; do
    cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-int-to-pointer-cast -DFELUCCA_SX_FRAMES=$F \
        -o "$OUT/usb_sx_test$F" tests/usb_sx_test.c
    "$OUT/usb_sx_test$F"
done
fi
