#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# tests/run_unit.sh, only the groups whose files changed since the tests last passed (Kris 13 Dec 2026: not every
# test on every build; Kris 21 Dec: one change ran them all, so by group now).
#   what is watched   every file git sees (tracked, and untracked but not ignored), except docs/ (the built sim and
#                     pages), tools/lab/ (Patch Lab), *.md and *.ps1; and the C compiler's version
#   the record        build/unit/passed.files: each file's sha1 as the last pass left them (written after the run, so
#                     the generated files count as the tests leave them). A failure keeps the old record: the same
#                     groups run again next time
#   the groups        group_of below: a file's groups (dsp seq app web tools usb; base: only the generators and
#                     mmio_check; none: no unit test reads it). A file it does not know runs EVERY group, as does a
#                     new compiler or no record: a missing entry costs time, never a missed test
#   sh tests/run_unit_changed.sh            the changed groups (or nothing)
#   FORCE=1 sh tests/run_unit_changed.sh    every group (flash.ps1 -ForceTests, menu T)
#   WHY=1 sh tests/run_unit_changed.sh      also list the changed files and the groups each one chose
#   DRY=1 WHY=1 sh tests/run_unit_changed.sh   only say what would run
set -e
cd "$(dirname "$0")/.."
REC=build/unit/passed.files
ALL="dsp seq app web tools usb"

group_of() {
    case "$1" in
    # read by no unit test (other builds, their own runners, the device build's tools)
    vibe/*|melodee/*|dock/*|loom/*|assets/*|.github/*|flash/*|tools/demo/*|tools/match/*|tools/compare/*|tools/laws/*) echo none ;;
    LICENSE*|*.bat|fmhub.json|.gitattributes|.gitignore|.gitmodules|build.sh|tools/fm1pkg_make.py|tools/flash_manifest.py) echo none ;;
    tools/lz4blk.py|tools/gen_logo.py|tools/gen_vibe_up.py|tools/gen_cheatsheet.py|tools/audition.py|tools/auto_bank.py) echo none ;;
    tools/enc_sim.c|tests/run_compare.sh|tests/run_docs.sh|tests/run_host.sh|tests/run_rate_compare.sh) echo none ;;
    tests/run_websim_tiles.sh|tests/run_dock_host.sh|tests/run_tests.sh|tests/dock_host_test.c|tests/websim*) echo none ;;
    tests/ldr*|tests/ota_test.c|tests/smk_*|tests/install_test.py|tests/demo_test.py|tests/link_test.py) echo none ;;
    tools/build.py) echo base ;;                                        # (mmio_check)
    # the engine's core: everything reads it
    firmware/src/mv_patch.*|firmware/src/mv_perf.h|firmware/src/mv_voice.*|firmware/src/mv_click.h) echo "$ALL" ;;
    firmware/gen/mv_params.h|firmware/gen/mv_factory.h|tools/gen_params.py|tools/mvance-params.yaml) echo "$ALL" ;;
    tools/bank/*|tools/make_bank.py|tools/mid2bank.c) echo "$ALL" ;;
    # DSP
    firmware/src/mv_osc.*|firmware/src/mv_filter.*|firmware/src/mv_fltx.*|firmware/src/sh101_vcf.h) echo "dsp seq app" ;;
    firmware/src/mv_env.*|firmware/src/mv_lfo.*|firmware/src/mv_fx.*|firmware/src/mv_reverb.*|firmware/src/mv_lim.*) echo "dsp seq app" ;;
    firmware/src/mv_pitch.*|firmware/src/mv_fixed.*|firmware/src/mv_rate.*|firmware/src/mv_dsp.c|firmware/src/audio_worker.h) echo "dsp seq app" ;;
    firmware/gen/mv_tables.h|firmware/gen/mv_rv_tables.h|firmware/gen/mv_wt.h|firmware/gen/mv_hsaw.h|firmware/gen/mv_jvtri.h) echo "dsp seq app" ;;
    tools/gen_tables.py|tools/gen_rv_tables.py|tools/gen_wt.py|tools/gen_hsaw.py|tools/wt/*) echo "dsp seq app" ;;
    # the sequencer (the web panels read it through the host build; mid2clip codes its clips)
    firmware/src/mv_seq.*|firmware/src/mv_clip.*|firmware/src/mv_link.*|firmware/src/mv_ramp.*) echo "seq app web tools" ;;
    firmware/src/mv_sedit.*|firmware/src/mv_arp.*) echo "seq app web" ;;
    firmware/gen/mv_pclips.h|firmware/gen/mv_flinks.h|firmware/gen/mv_fclips*|tools/patterns/*|tools/gen_seq_ccs.py) echo "seq app web tools" ;;
    tools/mid2clip.py) echo "seq app web tools" ;;
    # the app: panel, transfer, platform (the web tests drive the host build)
    firmware/src/mvance.c|firmware/src/mv_ui.*|firmware/src/mv_kui.*|firmware/src/mv_kit.*|firmware/src/mv_home.*) echo "app web" ;;
    firmware/src/mv_roll.*|firmware/src/mv_fader.h|firmware/src/mv_accel.h|firmware/src/mv_prog.*|firmware/src/mv_xfer.*) echo "app web" ;;
    firmware/src/mv_seqx.*|firmware/src/mv_debug.*|firmware/src/mv_build.h|firmware/src/mv_loom.h|firmware/src/platform.c|firmware/src/store.h) echo "app web" ;;
    firmware/src/gfx.c|firmware/src/lcd.c|firmware/src/libc.c|firmware/src/midi_uart.c|firmware/src/bootguard.h) echo "app web" ;;
    firmware/src/smk_wheel.h|firmware/src/ota.c|firmware/src/recovery.c|firmware/gen/mv_kit_gen.h|firmware/gen/felucca_font.h) echo "app web" ;;
    tools/gen_kit_ui.py) echo "app web" ;;
    # USB, the hardware layer, the loader
    firmware/src/usb.c|firmware/src/uac_out.*|firmware/src/uac_fir.h) echo "usb app" ;;
    firmware/hal/*) echo "base usb app" ;;
    firmware/loader/*) echo "base usb" ;;
    # the pages' code and its tools (bank-model.js: the FX-sync importers' test too)
    sim/bank/*) echo "web tools" ;;
    sim/*|library/*|third_party/*|tools/gen_library_page.py|tools/gen_web_params.py|tools/fm1_install.py) echo web ;;
    tools/jp8x2syx.py) echo tools ;;
    # the tests themselves
    tests/mv_fixed_test.c|tests/mv_patch_test.c|tests/mv_pitch_test.c|tests/mv_env_test.c|tests/mv_lfo_test.c) echo dsp ;;
    tests/mv_jvtri_test.c|tests/mv_lim_test.c|tests/mv_fx_snap_test.c|tests/mv_wtphase_test.c|tests/mv_flt_g_test.c) echo dsp ;;
    tests/mv_fltx_test.c|tests/mv_sine_test.c|tests/mv_ajsaw_test.c|tests/mv_hsaw_test.c|tests/mv_jfbk_test.c) echo dsp ;;
    tests/mv_wtwarp_test.c|tests/mv_wt_aud_test.c|tests/mv_wt_view_test.c|tests/mv_rate_test.c) echo dsp ;;
    tests/mv_arp_test.c|tests/mv_seq_test.c|tests/mv_seq_auto_test.c|tests/mv_sedit_test.c|tests/mv_clip_test.c) echo seq ;;
    tests/mv_link_test.c|tests/mv_pattern_test.c|tests/mv_voice_test.c|tests/mv_ramp_test.c) echo seq ;;
    tests/mv_fader_test.c|tests/mv_accel_test.c|tests/mv_prog_test.c|tests/mv_prog1_test.c) echo app ;;
    tests/sustain_test.py|tests/octctrl_test.py|tests/xfer_test.py|tests/panel_lower_test.py|tests/seq_xfer_test.py) echo app ;;
    tests/seq_auto_host_test.py|tests/seq_ramp_host_test.py) echo app ;;
    tests/host.c|tests/scripts/*) echo "app web" ;;
    tests/library_test.js) echo web ;;
    tests/mid2clip_test.py|tests/fx_sync_import_test.py|tests/jp8x2syx_test.py) echo tools ;;
    tests/uac_out_test.c|tests/uac_desc_test.c|tests/usb_sx_test.c) echo usb ;;
    *) echo "$ALL" ;;                                                   # (not known: everything)
    esac
}

snapshot() {                                    # "sha1  path" for every watched file, then the compiler
    git ls-files -co --exclude-standard | grep -Ev '^(docs/|tools/lab/)|\.(md|ps1)$' | LC_ALL=C sort \
        | while IFS= read -r f; do [ -f "$f" ] && printf '%s\n' "$f"; done | xargs -d '\n' sha1sum
    printf '%s  <cc>\n' "$(cc --version 2>/dev/null | head -1 | sha1sum | cut -c1-40)"
}

mkdir -p build/unit
now=$(mktemp); snapshot > "$now"
if [ -n "${FORCE:-}" ] || [ ! -f "$REC" ]; then
    groups="$ALL"; why="no record of a pass"; [ -n "${FORCE:-}" ] && why="forced"
else
    groups=""; why=""
    changed=$( { diff "$REC" "$now" || true; } | sed -n 's/^[<>] [0-9a-f]\{40\}  //p' | LC_ALL=C sort -u)
    for f in $changed; do
        if [ "$f" = "<cc>" ]; then g="$ALL"; else g=$(group_of "$f"); fi
        [ -n "${WHY:-}" ] && printf '  %-48s %s\n' "$f" "$g"
        for x in $g; do case " $groups " in *" $x "*) ;; *) groups="$groups $x" ;; esac; done
    done
    groups=$(printf '%s' "$groups" | sed 's/^ //')
fi
real=$(printf '%s' "$groups" | sed 's/\bnone\b//g; s/  */ /g; s/^ //; s/ $//')
if [ -z "$real" ]; then
    echo "unit tests: nothing they test has changed since they passed ($(date -r "$REC" '+%d %b %H:%M')): skipped"
    echo "            (flash.ps1 -ForceTests or menu T runs them all)"
    snapshot > "$REC"                           # (files no test reads changed: noted, so they stay quiet)
    rm -f "$now"; exit 0
fi
only=$(printf '%s' "$real" | sed 's/\bbase\b//g; s/  */ /g; s/^ //; s/ $//')
echo "unit tests: ${why:-changed since the last pass}: ${only:-generators and mmio_check only}"
if [ -n "${DRY:-}" ]; then rm -f "$now"; exit 0; fi
if [ -z "$only" ]; then UNIT_GROUPS="base" sh tests/run_unit.sh; else UNIT_GROUPS="$only" sh tests/run_unit.sh; fi
snapshot > "$REC"                               # (after the run: the generated files as the tests leave them)
rm -f "$now"
echo "unit tests: passed (recorded: the next build runs only what changes)"
