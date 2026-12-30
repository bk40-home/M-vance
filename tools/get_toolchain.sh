#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
# Download JieLi's Linux toolchain (clang 4.0.1 for pi32v2) and link it as DEST/toolchain.
#   tools/get_toolchain.sh [DEST]      (default: ~/.jieli)
# The server is slow or away now and then: five tries over about 8 minutes, each going on where the last one stopped
# (Kris 30 Dec 2026). JIELI_TOOLCHAIN_URL: another place to take it from.
set -e
URL="${JIELI_TOOLCHAIN_URL:-https://pkgman.jieliapp.com/s/linux-toolchain}"
DEST="${1:-$HOME/.jieli}"
mkdir -p "$DEST"
TMP="$(mktemp "$DEST/download.XXXXXX")"
trap 'rm -f "$TMP"' EXIT
trap 'exit 1' HUP INT TERM
ok=
for wait in 30 60 120 240 0; do                 # (the seconds before the next try; 0: the last one)
    if curl -fsSL --connect-timeout 30 --speed-limit 1000 --speed-time 60 -C - -o "$TMP" "$URL"; then
        ok=1
        break
    fi
    [ "$wait" = 0 ] && break
    echo "get_toolchain: no luck with $URL, again in $wait s" >&2
    sleep "$wait"
done
[ -n "$ok" ] || { echo "get_toolchain: $URL cannot be reached: try again later (nothing is wrong with the source)" >&2; exit 1; }
tar -xJf "$TMP" -C "$DEST"
TC="$(ls -d "$DEST"/jieli-linux-toolchains-* | sort | tail -1)"
ln -sfn "$(basename "$TC")" "$DEST/toolchain"
echo "JIELI_TOOLCHAIN=$DEST/toolchain ($(basename "$TC"))"
