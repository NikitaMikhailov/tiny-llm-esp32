// Языковая модель на ESP32. Откройте монитор порта (115200) и напишите начало сказки.
#include <Arduino.h>

#include "link.h"
#include "llm.h"
#include "model_data.h"

static Llm llm;
static float temperature = 0.8f, top_p = 0.9f;
static int max_new = 200;
static int *tokens;

static void generate(const char *prompt) {
  const int ctx = llm.context();
  const int n = llm.encode(prompt, tokens, ctx);
  if (n < 0) { io.println("Prompt is too long"); return; }
  int tok = tokens[0], made = 0;
  uint32_t t_gen = 0;
  const uint32_t t0 = millis();
  char buf[256];
  for (int pos = 0; pos < ctx && made < max_new; pos++) {
    float *logits = llm.forward(tok, pos);
    int next;
    if (pos + 1 < n) next = tokens[pos + 1];
    else {
      if (!made) t_gen = millis();
      next = llm.sample(logits, temperature, top_p);
      made++;
      if (next == 1 || next == 2) break;
    }
    io.write((const uint8_t *)buf, llm.decode(tok, next, buf, sizeof(buf)));
    tok = next;
    if ((pos & 15) == 0) delay(1);  // даём подышать системным задачам
  }
  const uint32_t now = millis();
  io.printf("\n[prompt %d tok, %lu ms | %d tok, %.1f tok/s | free heap %u]\n", n,
                (unsigned long)((made ? t_gen : now) - t0), made,
                made > 1 ? (made - 1) * 1000.0f / max<uint32_t>(1, now - t_gen) : 0.0f,
                (unsigned)ESP.getFreeHeap());
}

// Самопроверка: много раз перечитывает модель из flash и сверяет, повторяет одну и ту же
// генерацию (temp 0) и показывает, какой токен выбрался бы из испорченных (NaN) логитов.
static uint32_t flash_hash() {
  const uint32_t *p = (const uint32_t *)model_data;
  uint32_t h = 2166136261u;
  for (unsigned i = 0; i < model_data_len / 4; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

static void self_check(int seconds) {
  const uint32_t ref = flash_hash(), t0 = millis();
  uint32_t reads = 0, bad = 0, runs = 0, diff = 0, first = 0, nan = 0;
  while (millis() - t0 < seconds * 1000u) {
    for (int i = 0; i < 20; i++, reads++) bad += flash_hash() != ref;
    int tok = 1;
    uint32_t h = 0;
    for (int pos = 0; pos < 48; pos++) {
      float *l = llm.forward(tok, pos);
      for (int i = 0; i < llm.config().vocab; i++) nan += !isfinite(l[i]);
      tok = llm.sample(l, 0, 1);
      h = h * 31 + tok;
    }
    if (!runs++) first = h;
    diff += h != first;
    delay(1);
  }
  float *l = llm.forward(1, 0);
  for (int i = 0; i < llm.config().vocab; i++) l[i] = NAN;
  char b[64];
  const int t = llm.sample(l, 0.8f, 0.9f), n = llm.decode(5, t, b, 63);
  b[n] = 0;
  io.printf("hash %08lx | flash reads %lu, bad %lu | runs %lu, different %lu | NaN %lu | NaN token '%s'\n",
                (unsigned long)ref, (unsigned long)reads, (unsigned long)bad, (unsigned long)runs,
                (unsigned long)diff, (unsigned long)nan, b);
}

static void handle(String &line) {
  line.trim();
  if (line.startsWith("/temp ")) temperature = constrain(line.substring(6).toFloat(), 0.0f, 2.0f);
  else if (line.startsWith("/topp ")) top_p = constrain(line.substring(6).toFloat(), 0.05f, 1.0f);
  else if (line.startsWith("/len ")) max_new = constrain((int)line.substring(5).toInt(), 1, llm.context());
  else if (line.startsWith("/check")) { self_check(constrain((int)line.substring(6).toInt(), 5, 40)); return; }
  else if (line.startsWith("/")) { io.println("/temp 0..2   /topp 0.05..1   /len N   /check SEC"); return; }
  else { generate(line.c_str()); return; }
  io.printf("temp=%.2f topp=%.2f len=%d\n", temperature, top_p, max_new);
}

void setup() {
  Serial.setRxBufferSize(1024);
  Serial.begin(115200);
  delay(300);
  io.printf("\nFree heap before model: %u, largest block: %u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap());
  // Если памяти не хватит, сами уменьшаем контекст.
  int ctx = 512;
  while (!llm.begin(model_data, model_data_len, ctx)) {
    io.printf("ctx %d: %s\n", ctx, llm.error());
    ctx /= 2;
    if (ctx < 32) { io.println("Cannot start"); while (true) delay(1000); }
  }
  tokens = (int *)malloc(llm.context() * sizeof(int));
  if (!tokens) { io.println("Out of memory"); while (true) delay(1000); }
  llm.seed(esp_random());
  io.printf("Model ready: %d layers, ctx %d, RAM %u, free heap %u\n", (int)llm.config().layers,
                llm.context(), (unsigned)llm.ramUsed(), (unsigned)ESP.getFreeHeap());
  generate("Once upon a time");
  prompt();
}

void loop() {
  static String line;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == 0x10) { io.framed = true; line = ""; prompt(); }
    else if (c == '\r' || c == '\n') {
      if (line.length()) { if (!io.framed) io.println(); handle(line); line = ""; prompt(); }
    } else if ((c == 8 || c == 127) && line.length()) { line.remove(line.length() - 1); if (!io.framed) io.print("\b \b"); }
    else if (line.length() < 600) { line += c; if (!io.framed) io.write(c); }
  }
  delay(5);
}
