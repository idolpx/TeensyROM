#!/bin/sh
# Flash the newest TeensyROM (not TR+) image in build/firmware to the attached TR.
# flash-firmware.mjs identifies the board first and refuses a TR+ or a mismatch.
# Extra arguments go to tools/flash-firmware.mjs: --port <port>, --uid <id>, --check.
set -e
cd "$(dirname "$0")"
hex=$(ls -t build/firmware/TeensyROM_*.hex 2>/dev/null | head -n 1)
if [ -z "$hex" ]; then
  echo "No TeensyROM_*.hex in build/firmware; run ./build-tr.sh first." >&2
  exit 1
fi
echo "Image: $hex"
exec node tools/flash-firmware.mjs --hex "$hex" "$@"
