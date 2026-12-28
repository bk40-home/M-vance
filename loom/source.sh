#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The source archive the Loom's recipe pins: this commit with third_party/fm1-kit inside, under one top folder. (GitHub's
# own tag archive leaves submodules out.) The same commit gives the same bytes. GNU tar.
#   sh loom/source.sh 4.6 build      -> build/jt80x0-4.6-loom-source.tar.gz
set -e
cd "$(dirname "$0")/.."
V=$1; OUT=$(cd "$2" && pwd); N=jt80x0-$V-loom-source; K=third_party/fm1-kit
T=$(mktemp -d)
git archive --format=tar --prefix="$N/" -o "$T/a.tar" HEAD
git -C "$K" archive --format=tar --prefix="$N/$K/" -o "$T/b.tar" "$(git rev-parse "HEAD:$K")"
tar --concatenate --file="$T/a.tar" "$T/b.tar"
gzip -n -9 -c "$T/a.tar" > "$OUT/$N.tar.gz"
rm -r "$T"
sha256sum "$OUT/$N.tar.gz"
