#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# tests/run_unit.sh only when something it tests has changed since it last passed (Kris 13 Dec 2026: flash.ps1 ran
# every test on every build). The fingerprint: the C compiler's version and the contents of every file git sees
# (tracked, and untracked but not ignored), except docs/ (the built sim and pages), tools/lab/ (Patch Lab: not in the
# unit tests), *.md and *.ps1. A pass stores it in build/unit/passed.sha1; a failure removes it, so the next run tests.
#   sh tests/run_unit_changed.sh            skip when unchanged
#   FORCE=1 sh tests/run_unit_changed.sh    run them anyway (flash.ps1 -ForceTests, menu T)
set -e
cd "$(dirname "$0")/.."
STAMP=build/unit/passed.sha1

fingerprint() {
    {
        cc --version 2>/dev/null | head -1
        git ls-files -co --exclude-standard | grep -Ev '^(docs/|tools/lab/)|\.(md|ps1)$' | LC_ALL=C sort \
            | while IFS= read -r f; do [ -f "$f" ] && printf '%s\n' "$f"; done | xargs -d '\n' sha1sum
    } | sha1sum | cut -c1-40
}

now=$(fingerprint)
if [ -z "${FORCE:-}" ] && [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$now" ]; then
    echo "unit tests: nothing they test has changed since they passed ($(date -r "$STAMP" '+%d %b %H:%M')): skipped"
    echo "            (flash.ps1 -ForceTests or menu T runs them anyway)"
    exit 0
fi
rm -f "$STAMP"
sh tests/run_unit.sh
mkdir -p build/unit
fingerprint > "$STAMP"                          # (after the run: the generated files as the tests leave them)
echo "unit tests: passed (stamped: the next build skips them until something changes)"
