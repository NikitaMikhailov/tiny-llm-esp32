#!/bin/bash
# Обновляет только программу, модель на плате не трогает: tools/flash_app.sh [guppy|guppy_test]
set -euo pipefail
cd "$(dirname "$0")/.."
ENV=${1:-guppy}
PORT=$(ls /dev/cu.usbserial* | head -1)
if lsof "$PORT" >/dev/null 2>&1; then echo "Порт занят: закройте чат"; exit 1; fi
uvx platformio run -e "$ENV"
BIN=.pio/build/$ENV/firmware.bin
[ "$(stat -f %z "$BIN")" -le $((0xF5000)) ] || { echo "Программа больше своего раздела"; exit 1; }
uvx esptool --chip esp32 --port "$PORT" --baud 460800 write-flash --flash-mode keep --flash-size 4MB 0x10000 "$BIN" ||
uvx esptool --chip esp32 --port "$PORT" --baud 230400 write-flash --flash-mode keep --flash-size 4MB 0x10000 "$BIN"
