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
      if (fire) fire_page(b, p);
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

  // Огонь продолжает печатное пламя под окном: тот же контур в том же масштабе (0,17 мм в точке), только поднят и шевелится.
  // Кривая идёт из прошлой точки через (mx, my) в (x, y); y считается от низа экрана, tip - кончик языка.
  struct Point { float mx, my, x, y; uint8_t tip; };

  void flames(uint32_t now) {
    static const Point kFlame[] = {
        {0, 0, -10.3f, -29.5f, 0},
        {-9.0f, -11.8f, 3.1f, 29.5f, 1},
        {15.8f, 14.8f, 23.4f, 3.0f, 0},
        {33.6f, 20.7f, 36.1f, 43.7f, 1},
        {53.9f, 26.6f, 61.5f, 8.9f, 0},
        {74.1f, 26.6f, 84.3f, 47.2f, 1},
        {98.5f, 23.6f, 102.0f, 0.0f, 0},
        {114.7f, 8.9f, 122.3f, 35.4f, 1},
        {131.2f, 11.8f, 136.0f, -17.7f, 0}};
    outline(kFlame, sizeof(kFlame) / sizeof(Point), now, high_);
  }

  // Высота пламени в каждом столбце
  void outline(const Point *p, int n, uint32_t now, uint8_t *out) {
    const bool hot = mode_ == kThink;
    const int t = now / (hot ? 22 : 40);
    const float lift = hot ? 13 : 1;
    float ax = 0, ay = 0, old = 0;
    memset(out, 0, W);
    for (int i = 0; i < n; i++) {
      const int a = i * 19, sway = s(t + a) + s(t * 2 + a * 3) / 2, jump = s(t + a * 2 + 9) + s(t * 3 + a) / 2;  // +-96
      const float dx = p[i].tip ? sway / 22.0f : sway / 60.0f, dy = p[i].tip ? jump / 18.0f : jump / 48.0f;
      const float x = p[i].x + dx, y = p[i].y + lift + dy;
      if (i) {
        const float mx = p[i].mx + (dx + old) / 2, my = p[i].my + lift + dy / 2;
        for (int k = 0; k <= 80; k++) {
          const float u = k / 80.0f, A = 2 * (u - .5f) * (u - 1), B = 4 * u * (1 - u), C = 2 * u * (u - .5f);
          const int c = lroundf(A * ax + B * mx + C * x), h = lroundf(A * ay + B * my + C * y);
          if (c >= 0 && c < W && h > out[c]) out[c] = h > H ? H : h;
        }
      }
      ax = x; ay = y; old = dx;
    }
  }

  void fire_page(uint8_t *b, int page) {
    for (int x = 0; x < W; x++) {
      for (int k = 0; k < 8; k++) if (H - 1 - page * 8 - k < high_[x]) b[x] |= 1 << k;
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
