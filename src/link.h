#pragma once
#include <Arduino.h>

// Драйвер CP2102 в macOS иногда бесконечно повторяет последний пакет. Поэтому tools/chat.py
// включает (байт 0x10) режим кадров: 0x02, номер, сумма, текст, 0x03 - и отбрасывает повторы.
// Обычный монитор порта получает просто текст.
class Link : public Print {
 public:
  bool framed = false;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    if (!framed) return Serial.write(p, n);
    for (size_t i = 0; i < n;) {
      uint8_t f[48];
      int k = 7;
      uint16_t sum = 7 * 31 + seq_;
      for (; i < n && k < 47; i++)
        if (p[i] != 2 && p[i] != 3) { f[k++] = p[i]; sum = sum * 31 + p[i]; }
      char h[7];
      snprintf(h, sizeof(h), "%02x%04x", seq_, sum);
      f[0] = 2; memcpy(f + 1, h, 6); f[k++] = 3;
      for (int copy = 0; copy < 3; copy++) Serial.write(f, k);  // повтор может испортить кадр
      seq_++;
    }
    return n;
  }
  using Print::write;

 private:
  uint8_t seq_ = 0;
};
static Link io;

static void prompt() { io.print(io.framed ? "\x04" : "\n> "); }
