#include "screen.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp_log.h>

Stove stove;
static volatile int address;
static bool swapped;
static uint32_t look_at;

static bool send(int page, int x, const uint8_t *data, int n) {
  for (int k; n > 0; x += k, data += k, n -= k) {
    k = n < 64 ? n : 64;
    const uint8_t to[] = {0x80, uint8_t(0xB0 | page), 0x80, uint8_t(x & 15), 0x80, uint8_t(0x10 | x >> 4), 0x40};
    Wire.beginTransmission(address);
    Wire.write(to, sizeof(to));
    Wire.write(data, k);
    if (Wire.endTransmission()) return false;
  }
  return true;
}

static bool answers(int a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

static void find() {
  for (int turn = 0; turn < 2; turn++, swapped = !swapped) {
    Wire.end();
    if (!Wire.begin(swapped ? 22 : 21, swapped ? 21 : 22, 400000)) continue;
    Wire.setTimeOut(20);
    const int a = answers(0x3C) ? 0x3C : answers(0x3D) ? 0x3D : 0;
    if (!a) continue;
    static const uint8_t init[] = {0x00, 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x02, 0xA1,
                                   0xC8, 0xDA, 0x12, 0x81, 0x9F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0x2E};
    Wire.beginTransmission(a);
    Wire.write(init, sizeof(init));
    if (Wire.endTransmission()) continue;
    address = a;
    stove.forget();
    if (!stove.tick(millis(), send)) { address = 0; continue; }  // сначала картинка, потом свет: без мусора при включении
    Wire.beginTransmission(a);
    Wire.write(0x00); Wire.write(0xAF);
    if (Wire.endTransmission()) { address = 0; continue; }
    return;
  }
}

void screen_begin() {
  esp_log_level_set("i2c.master", ESP_LOG_NONE);  // пустая шина - не ошибка
  stove.begin();
  find();
  look_at = millis() + 3000;
}

void screen_tick() {
  const uint32_t now = millis();
  if (address) {
    if (!stove.tick(now, send)) { address = 0; look_at = now + 1000; }
  } else if ((int32_t)(now - look_at) >= 0) {
    find();
    look_at = millis() + 3000;
  }
}

int screen_address() { return address; }
bool screen_swapped() { return swapped; }
