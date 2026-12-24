#!/bin/bash
# Собирает и записывает на ESP32 прошивку и модель GuppyLM. Старое содержимое платы заменяется.
set -euo pipefail
cd "$(dirname "$0")/.."
PORT=${1:-$(ls /dev/cu.usbserial* | head -1)}
if lsof "$PORT" >/dev/null 2>&1; then echo "Порт занят: закройте чат"; exit 1; fi
[ -f model/guppy.bin ] || uv run --with numpy python tools/convert_guppy.py model/guppy/pytorch_model.bin model/guppy/tokenizer.json model/guppy.bin
ENV=${2:-guppy}
uvx platformio run -e "$ENV"
B=.pio/build/$ENV
[ "$(stat -f %z $B/firmware.bin)" -le $((0xF5000)) ] || { echo "Программа больше своего раздела"; exit 1; }
write() { uvx esptool --chip esp32 --port "$PORT" --baud "$1" write-flash --flash-mode keep --flash-size 4MB \
  0x1000 $B/bootloader.bin 0x8000 $B/partitions.bin 0x10000 $B/firmware.bin 0x105000 model/guppy.bin; }
# Быстрая скорость иногда сбоит; esptool сверяет хеш, при ошибке повторяем медленнее.
write 460800 || write 230400
