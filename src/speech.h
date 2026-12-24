// Домовой обучен на маленьких буквах. Здесь возвращаем заглавные в начале фраз и следим,
// чтобы наружу не ушла половина русской буквы (токен может кончиться посреди неё).
#pragma once
#include <stdint.h>

class Speech {
 public:
  template <class Emit> bool feed(const char *s, int n, Emit emit) {
    for (int i = 0; i < n; i++) {
      const uint8_t c = s[i];
      if ((c & 0xC0) != 0x80) have_ = 0;  // начало нового символа, недописанный старый выбрасываем
      else if (!have_) continue;
      buf_[have_++] = c;
      if (have_ < (c < 0x80 || have_ > 1 ? 1 : 2)) continue;
      if ((uint8_t)buf_[0] >= 0xE0) { have_ = 0; continue; }  // таких символов в его речи нет
      if (big_ && have_ == 2) {
        int u = ((uint8_t)buf_[0] & 31) << 6 | ((uint8_t)buf_[1] & 63);
        if (u >= 0x430 && u <= 0x44F) u -= 32;
        else if (u == 0x451) u = 0x401;
        buf_[0] = 0xC0 | u >> 6; buf_[1] = 0x80 | (u & 63);
        big_ = false;
      } else if (have_ == 1 && (c == '.' || c == '!' || c == '?')) big_ = true;
      else if (have_ == 1 && c != ' ') big_ = false;
      const int k = have_;
      have_ = 0;
      if (!emit(buf_, k)) return false;
    }
    return true;
  }

 private:
  char buf_[4];
  int have_ = 0;
  bool big_ = true;
};
