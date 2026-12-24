#!/bin/bash
# Собирает демо для браузера в build/hf/demo. Проверить: python3 -m http.server -d build/hf/demo 8125
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/hf/demo; mkdir -p $OUT
uvx --from ziglang==0.15.1 python-zig c++ -target wasm32-wasi -mexec-model=reactor -std=c++17 -O3 -fno-exceptions -fno-rtti \
  -mcpu=baseline+simd128 -Wl,--strip-all -o $OUT/tikhon.wasm src/guppy.cpp hf/demo/web.cpp
cp model/domovoy.bin hf/demo/worker.js LICENSE $OUT/
[ ! -f tools/demo_page.py ] || python3 tools/demo_page.py
