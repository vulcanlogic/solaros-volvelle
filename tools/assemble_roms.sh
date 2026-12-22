#!/bin/sh
# SPDX-License-Identifier: EUPL-1.2
# assemble_roms.sh — assembles the system chrome ROMs (status, launcher)
# from the vendored sources with the vendored stock uxnasm. Assembly
# happens on the host, never on the device (the stock-tooling invariant).
#
# usage: tools/assemble_roms.sh [output-dir]
# The app embeds the ROMs found in the output directory at build time.
set -e
OUT="${1:-build/roms}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UXNASM="$ROOT/vendor/volvelle/uxnasm/uxnasm"

if [ ! -x "$UXNASM" ]; then
    cc -std=c11 -O2 -o "$UXNASM" "$UXNASM.c"
fi

mkdir -p "$OUT"
for source in status/status launcher/launcher; do
    name="${source#*/}"
    if [ -f "$ROOT/vendor/volvelle/apps/$source.tal" ]; then
        "$UXNASM" "$ROOT/vendor/volvelle/apps/$source.tal" "$OUT/$name.rom" >/dev/null
        echo "assembled $OUT/$name.rom"
    else
        echo "missing $ROOT/vendor/volvelle/apps/$source.tal" >&2
        exit 1
    fi
done
