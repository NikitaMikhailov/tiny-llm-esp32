// Движок Тихона для браузера: тот же guppy.cpp, что на плате. Вызывает worker.js.
#include <stdlib.h>
#include <string.h>

#include "../../src/guppy.h"
#include "../../src/speech.h"

static Guppy g;
static History talk;
static Speech speech;
static char in[4096], out[256];
static int pos = 0;
static float temp = 0, *logits = nullptr;
static bool first = true;

#define API(name) extern "C" __attribute__((export_name(#name)))

API(model_room) void *model_room(int n) { return malloc(n); }
API(input) char *input() { return in; }
API(output) char *output() { return out; }
API(start) int start(const uint8_t *model, int size, int context, int seed) { g.seed(seed); return g.begin(model, size, context); }
API(clear) void clear() { talk.clear(); }
API(remember) void remember() { talk.add(in, in + strlen(in) + 1); }  // в input лежит "вопрос\0ответ\0"

// Вопрос в input. 0 = слишком длинный.
API(ask) int ask(float temperature) {
  static int t[128 + Guppy::kRoom];
  const int n = g.encodeTalk(talk, in, t, g.context() - Guppy::kRoom);
  if (n <= 0) return 0;
  temp = temperature; pos = n; first = true; speech = Speech();
  logits = g.prompt(t, n);
  return n;
}

// Следующий кусочек ответа в output: его длина в байтах, -1 = конец.
API(next) int next() {
  if (!logits) return -1;
  const int tok = g.sample(logits, temp, 50);
  if (tok < 3) { logits = nullptr; return -1; }
  int len, k = 0;
  const char *s = g.text(tok, &len);
  if (first && len && *s == ' ') { s++; len--; }
  first = false;
  speech.feed(s, len, [&](const char *p, int n) { if (k + n < (int)sizeof(out)) { memcpy(out + k, p, n); k += n; } return true; });
  logits = pos >= g.context() ? nullptr : g.forward(&tok, 1, pos);
  pos++;
  return k;
}
