// Экран без железа: c++ -std=c++17 -g -fsanitize=address,undefined -o /tmp/s test/test_stove.cpp && /tmp/s [куда сложить кадры .pgm]
#include <assert.h>
#include <stdio.h>
#include <string>

#include "../src/stove.h"

static uint8_t glass[8][128];
static int sent;
static bool alive = true;
static bool send(int p, int x, const uint8_t *d, int n) {
  assert(p >= 0 && p < 8 && x >= 0 && n > 0 && x + n <= 128);
  if (!alive) return false;
  memcpy(glass[p] + x, d, n); sent += n;
  return true;
}
static int lit() { int n = 0; for (auto &p : glass) for (uint8_t b : p) n += __builtin_popcount(b); return n; }
static void shot(const char *dir, const char *name) {
  if (!dir) return;
  FILE *f = fopen((std::string(dir) + "/" + name + ".pgm").c_str(), "wb");
  fprintf(f, "P5 128 64 255\n");
  for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) fputc(glass[y / 8][x] >> (y & 7) & 1 ? 255 : 0, f);
  fclose(f);
}

int main(int argc, char **argv) {
  const char *dir = argc > 1 ? argv[1] : nullptr;
  static Stove s;
  memset(glass, 0xFF, sizeof(glass));  // при включении на экране мусор
  s.begin();
  uint32_t t = 1000;
  s.tick(t, send); assert(sent == 1024); shot(dir, "fire1");
  s.tick(t += 50, send); assert(sent == 1024);  // рано
  s.tick(t += 700, send); assert(sent > 1024); shot(dir, "fire2");
  s.tick(t += 900, send); shot(dir, "fire3");
  const int low = lit();
  s.think(); s.tick(t += 300, send); assert(lit() > low); shot(dir, "think");

  auto say = [&](const char *x) { for (const char *p = x; *p;) { const char *q = p; Stove::glyph(p); s.say(q, p - q); } };
  say("Не брал."); s.tick(t, send); shot(dir, "talk0");
  sent = 0; say(" Ну"); s.tick(t += 70, send); assert(sent < 60);  // ушли только новые буквы
  say(" брал. Чтоб порядок был."); s.tick(t += 70, send); shot(dir, "talk1");
  s.done(t); s.tick(t + 29000, send); const int text = lit(); s.tick(t += 31000, send); assert(lit() != text);

  s.think();
  say("Жил-был ёжик. Съел гриб, щёлкнул зубами, выгнал мышь из-под печки и уснул. А мышь вернулась, хвостом махнула и крошку унесла! Вот и вся сказка. Чего ещё ждёшь?");
  s.tick(t, send); shot(dir, "long_end");
  s.done(t); s.tick(t + 5000, send); shot(dir, "long_start");
  for (int i = 0; i < 200; i++) s.tick(t + 5000 + i * 100, send);
  t += 100000; s.tick(t, send);

  s.note("Подключись к сети\nDomovoy-1A2F\nпароль 12345678\nи открой\n192.168.4.1");
  t = 26000 * 20; s.tick(t, send); shot(dir, "setup");
  s.tick(t + 21000, send); shot(dir, "setup_fire"); s.note("Я дома!\ndomovoy.local\n192.168.178.123");
  s.tick(t += 26000, send); shot(dir, "home"); s.note("");

  s.think(); say("АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ абвгдеёжзийклмнопрстуфхцчшщъыьэюя 0123456789 .,!?-:;\"()"); s.tick(t, send); shot(dir, "font");
  for (const char *p = "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдеёжзийклмнопрстуфхцчшщъыьэюя0123456789 .,!?-:"; *p;) assert(Stove::glyph(p)->code);

  // Очень длинный ответ, слово шире экрана, непонятные символы - ничего не портится
  s.think(); for (int i = 0; i < 90; i++) say(i % 3 ? "щ" : "\xF0\x9F\x98\x80w"); say("\n\n\n"); for (int i = 0; i < 300; i++) say(" а"); 
  s.tick(t, send); s.done(t); for (int i = 0; i < 900; i++) s.tick(t += 100, send);
  // Экран отключили и вернули
  alive = false; assert(!s.tick(t += 500, send)); alive = true; sent = 0; assert(s.tick(t += 5, send) && sent == 1024);
  puts("OK");
}
