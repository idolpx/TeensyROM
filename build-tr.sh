#!/bin/sh
# Build the TeensyROM (Fab 0.2/0.3) dual-boot firmware into build/firmware.
# Extra arguments go to tools/build-firmware.mjs (see its header for options).
set -e
cd "$(dirname "$0")"
exec node tools/build-firmware.mjs --target tr --force "$@"
