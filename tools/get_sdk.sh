#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
# The three files of JieLi's AC79 SDK that a package carries (boot code and its settings, Apache-2.0), checked, into
# DEST/cpu/wl82/tools. A whole SDK checkout (~/fw-AC79_AIoT_SDK) does as well: this is for a machine without one.
#   tools/get_sdk.sh [DEST]       (default: ~/.ac79-sdk; then AC79_SDK=~/.ac79-sdk sh build-base.sh)
set -e
DEST="${1:-$HOME/.ac79-sdk}"
URL=https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git
TAG=AC79NN_SDK_V1.2.1_2023-12-13
T=cpu/wl82/tools
check() {
    ( cd "$1/$T" 2>/dev/null && sha256sum -c - >/dev/null 2>&1 <<'SUMS'
4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4  uboot.boot
276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b  cfg_tool.bin
41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d  cfg/eq_cfg_hw.bin
SUMS
    )
}
if check "$DEST"; then echo "get_sdk: $DEST has them"; exit 0; fi
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
trap 'exit 1' HUP INT TERM
ok=
for wait in 20 60 120 240 0; do                 # (gitee.com drops a clone now and then. 0: the last try)
    rm -rf "$TMP/sdk"
    if git clone -q --depth 1 --branch "$TAG" "$URL" "$TMP/sdk"; then ok=1; break; fi
    [ "$wait" = 0 ] && break
    echo "get_sdk: no luck with $URL, again in $wait s" >&2
    sleep "$wait"
done
[ -n "$ok" ] || { echo "get_sdk: $URL cannot be reached: try again later (nothing is wrong with the source)" >&2; exit 1; }
check "$TMP/sdk" || { echo "get_sdk: $TAG's files are not the ones expected: not taken" >&2; exit 1; }
mkdir -p "$DEST/$T/cfg"
for f in uboot.boot cfg_tool.bin cfg/eq_cfg_hw.bin; do cp "$TMP/sdk/$T/$f" "$DEST/$T/$f"; done
[ ! -f "$TMP/sdk/LICENSE" ] || cp "$TMP/sdk/LICENSE" "$DEST/"
check "$DEST"
echo "AC79_SDK=$DEST"
