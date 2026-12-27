// Картинка на экране в печке: огонь, а поверх него речь Тихона. Без железа, поэтому проверяется и на Mac.
// Экран 128x64 рисуется полосами по 8 рядов; наружу уходят только изменившиеся столбцы.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "font.h"

class Stove {
 public:
  static const int W = 128, H = 64, kRow = 12, kRows = 5, kLeft = 2;
  // Отправить n столбцов полосы page начиная с x. false = экран не ответил.
  typedef bool (*Send)(int page, int x, const uint8_t *data, int n);

  void begin() {
    for (int i = 0; i < 64; i++) sin_[i] = lroundf(sinf(i * 6.2831853f / 64) * 64);
    forget();
  }
  void forget() { fresh_ = true; }  // экран включили заново: перерисовать целиком

  void think() { mode_ = kThink; dirty_ = true; }
  void say(const char *s, int n) {  // только целые буквы
    if (mode_ != kTalk) { mode_ = kTalk; len_ = 0; top_ = 0; }
    done_ = false;
    if (len_ + n < (int)sizeof(text_)) { memcpy(text_ + len_, s, n); len_ += n; text_[len_] = 0; }
    dirty_ = true;
  }
  void done(uint32_t now) {  // договорил: ответ ещё повисит на экране
    if (mode_ != kTalk) mode_ = kFire;
    done_ = true; said_at_ = now; dirty_ = true;
  }
  // Подсказка вместо огня, строки через \n; "" - убрать
  void note(const char *s) {
    if (!strcmp(note_, s)) return;
    strncpy(note_, s, sizeof(note_) - 1);
    dirty_ = true;
  }
  bool noted() const { return note_[0]; }

  // Звать часто: сам решает, пора ли рисовать. false = экран отвалился.
  bool tick(uint32_t now, Send send) {
    if (mode_ == kTalk) {
      const int lines = wrap(text_, len_);
      int top = lines > kRows ? lines - kRows : 0;
      if (done_) {
        // Длинный ответ листаем с начала по строке, на концах задерживаемся.
        const uint32_t age = now - said_at_, lap = 3000 + top * 1500 + 4000;
        if (age > (top ? 4000 + 2 * lap : 30000)) { mode_ = kFire; done_ = false; }
        else if (top && age > 4000) {
          const uint32_t a = (age - 4000) % lap;
          const int k = a < 3000 ? 0 : (a - 3000) / 1500 + 1;
          if (k < top) top = k;
        }
      }
      if (top != top_) { top_ = top; dirty_ = true; }
    }
    // Неподвижные буквы выжигают экран, поэтому подсказку иногда сменяет огонь.
    const bool noting = mode_ == kFire && note_[0] && now % 26000 < 20000;
    const bool fire = mode_ == kThink || (mode_ == kFire && !noting);
    if (noting != noting_) { noting_ = noting; dirty_ = true; }
    if (!dirty_ && !fresh_ && !(fire && now - drawn_ >= (mode_ == kThink ? 300u : 110u))) return true;
    dirty_ = false;
    drawn_ = now;
    if (noting) wrap(note_, strlen(note_));
    if (fire) flames(now);
    uint8_t b[W];
    for (int p = 0; p < H / 8; p++) {
      memset(b, 0, W);
      if (fire) fire_page(b, p, now);
      else if (noting) text_page(b, p, note_, 0, lines_, true);
      else text_page(b, p, text_, top_, lines_, false);
      int x0 = 0, x1 = W;
      if (!fresh_) {
        while (x0 < W && b[x0] == shown_[p][x0]) x0++;
        while (x1 > x0 && b[x1 - 1] == shown_[p][x1 - 1]) x1--;
      }
      if (x0 == x1) continue;
      if (!send(p, x0, b + x0, x1 - x0)) { fresh_ = true; return false; }
      memcpy(shown_[p] + x0, b + x0, x1 - x0);
    }
    fresh_ = false;
    return true;
  }

  static const Glyph *glyph(const char *&s) {
    unsigned c = (uint8_t)*s++;
    if (c >= 0xC0) {
      c &= c >= 0xF0 ? 7 : c >= 0xE0 ? 15 : 31;
      while (((uint8_t)*s & 0xC0) == 0x80) c = c << 6 | ((uint8_t)*s++ & 63);
    }
    int a = 0, b = sizeof(FONT) / sizeof(*FONT) - 1;
    while (a <= b) {
      const int m = (a + b) / 2;
      if (FONT[m].code == c) return &FONT[m];
      if (FONT[m].code < c) a = m + 1; else b = m - 1;
    }
    static const Glyph box = {0, 5, {0x3FE, 0x202, 0x202, 0x202, 0x3FE}};
    return &box;
  }

 private:
  enum Mode { kFire, kThink, kTalk };
  static const int kMaxLines = 32;

  int s(int a) const { return sin_[a & 63]; }  // -64..64

  // Делит текст на строки по словам; начала строк в line_
  int wrap(const char *t, int n) {
    lines_ = 0;
    int from = 0, space = -1, x = kLeft;
    line_[0] = 0;
    for (const char *p = t, *end = t + n; p < end;) {
      const int at = p - t;
      if (*p == '\n') { if (!cut(at + 1)) break; from = at + 1; x = kLeft; space = -1; p++; continue; }
      const Glyph *g = glyph(p);
      if (g->code == ' ') space = at;
      else if (x + g->w > W) {
        const int next = space >= 0 ? space + 1 : at;
        if (next == from || !cut(next)) break;
        from = next; x = kLeft; space = -1; p = t + next;
        continue;
      }
      x += g->w + 1;
    }
    line_[++lines_] = n;
    return lines_;
  }
  bool cut(int at) {
    if (lines_ + 2 >= kMaxLines) return false;
    line_[++lines_] = at;
    return true;
  }

  void text_page(uint8_t *b, int page, const char *t, int top, int lines, bool center) {
    const int rows = lines - top < kRows ? lines - top : kRows, y0 = center ? (H - rows * kRow) / 2 : 2;
    for (int i = 0; i < rows; i++) {
      const int y = y0 + i * kRow - page * 8;
      if (y <= -kRow || y >= 8) continue;
      const char *from = t + line_[top + i], *end = t + line_[top + i + 1];
      while (end > from && (end[-1] == ' ' || end[-1] == '\n')) end--;
      int x = kLeft;
      if (center) {
        x = 0;
        for (const char *p = from; p < end;) x += glyph(p)->w + 1;
        x = (W + 1 - x) / 2;
      }
      for (const char *p = from; p < end;) {
        const Glyph *g = glyph(p);
        for (int k = 0; k < g->w && x + k < W; k++) b[x + k] |= y >= 0 ? g->col[k] << y : g->col[k] >> -y;
        x += g->w + 1;
      }
    }
  }

  // Высота языков пламени в каждом столбце
  void flames(uint32_t now) {
    const int t = now / 24, tall = mode_ == kThink ? 56 : 40;
    for (int x = 0; x < W; x++) {
      const int wave = s(x * 3 + t) + s(x * 5 - t * 2 + 20) + s(x * 9 + t * 3) / 2;  // +-160
      const int side = x < W / 2 ? x : W - 1 - x, arch = side < 40 ? side * 64 / 40 : 64;
      const int h = (tall * arch / 64) * (230 + wave) / 300;
      high_[x] = h < 2 ? 2 : h > 62 ? 62 : h;
    }
  }

  void fire_page(uint8_t *b, int page, uint32_t now) {
    static const uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const int t = now / 24;
    for (int bit = 0; bit < 8; bit++) {
      const int y = page * 8 + bit, up = H - 1 - y;
      const int sway = s(up * 2 - t * 2) * up / 700;
      for (int x = 0; x < W; x++) {
        const int k = x + sway, h = high_[k < 0 ? 0 : k >= W ? W - 1 : k];
        // Кончики языков редеют, внутри у самых дров тёмная сердцевина
        const int edge = h - up, heat = edge * 16 / (h / 2 + 3);
        if (edge > 0 && heat > kBayer[y & 3][x & 3]) b[x] |= 1 << bit;
      }
    }
    // Искры
    for (int i = 0; i < 7; i++) {
      const int life = (now / 30 + i * 37) % 90, y = H - 14 - life * 2 / 3;
      const int x = 22 + (i * 53 + (now / 30 + i * 37) / 90 * 29) % 84 + s(life + i * 9) / 16;
      if (y >= 0 && y / 8 == page && life < 40 + i * 7) b[x] |= 1 << (y & 7);
    }
    // Дрова: тёмные, со светлым краем
    log(b, page, 18, 47, 80);
    log(b, page, 34, 55, 80);
  }

  void log(uint8_t *b, int page, int x0, int y0, int w) {
    for (int y = y0; y < y0 + 9 && y < H; y++) {
      if (y / 8 != page) continue;
      const int in = y == y0 || y == y0 + 8 ? 2 : y == y0 + 1 || y == y0 + 7 ? 1 : 0;
      for (int x = x0 + in; x < x0 + w - in; x++) {
        const bool rim = y == y0 || y == y0 + 8 || x == x0 + in || x == x0 + w - in - 1;
        const int dx = x - (x0 + w - 6), dy = y - (y0 + 4);
        const bool ring = dx * dx + dy * dy <= 5 && dx * dx + dy * dy >= 2;
        const bool bark = (y - y0 == 3 && (x * 7 / 9) % 11 < 6 && x < x0 + w - 14) || (y - y0 == 5 && (x + 5) % 13 < 5 && x < x0 + w - 14);
        if (rim || ring || bark) b[x] |= 1 << (y & 7); else b[x] &= ~(1 << (y & 7));
      }
    }
  }

  Mode mode_ = kFire;
  bool dirty_ = true, fresh_ = true, done_ = false, noting_ = false;
  uint32_t drawn_ = 0, said_at_ = 0;
  int len_ = 0, top_ = 0, lines_ = 0;
  char text_[384] = "", note_[112] = "";
  uint16_t line_[kMaxLines + 1];
  int8_t sin_[64];
  uint8_t high_[W], shown_[H / 8][W];
};
