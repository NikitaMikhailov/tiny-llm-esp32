#!/bin/bash
# Записывает домового на ESP32: tools/flash_domovoy.sh [all|app|model] [domovoy|domovoy_test] [файл модели]
set -euo pipefail
cd "$(dirname "$0")/.."
WHAT=${1:-all}; ENV=${2:-domovoy}; MODEL=${3:-model/domovoy.bin}
PORT=$(ls /dev/cu.usbserial* | head -1)
if lsof "$PORT" >/dev/null 2>&1; then echo "Порт занят: закройте чат"; exit 1; fi
B=.pio/build/$ENV
ARGS=()
if [ "$WHAT" != model ]; then
  uvx platformio run -e "$ENV"
  [ "$(stat -f %z "$B/firmware.bin")" -le $((0x140000)) ] || { echo "Программа больше своего раздела"; exit 1; }
  ARGS+=(0x10000 "$B/firmware.bin")
fi
[ "$WHAT" != all ] || ARGS+=(0x1000 "$B/bootloader.bin" 0x8000 "$B/partitions.bin")
if [ "$WHAT" != app ]; then
  [ "$(stat -f %z "$MODEL")" -le $((0x2B0000)) ] || { echo "Модель больше своего раздела"; exit 1; }
  ARGS+=(0x150000 "$MODEL")
fi
write() { uvx esptool --chip esp32 --port "$PORT" --baud "$1" write-flash --flash-mode keep --flash-size 4MB "${ARGS[@]}"; }
write 460800 || write 230400
