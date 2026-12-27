// Чат с домовым (или рыбкой GuppyLM) по USB и Wi-Fi. Модель лежит в отдельном разделе flash и читается прямо оттуда.
#include <Arduino.h>
#include <esp_partition.h>

#include "guppy.h"
#include "link.h"
#include "screen.h"
#include "speech.h"
#include "web.h"

static Guppy g;
static const size_t kReserve = 51500;  // столько RAM оставляем Wi-Fi и серверу на работу
static float temperature = 0.5f;
static int *tokens;

// Второе ядро считает половину строк каждой матрицы.
static TaskHandle_t worker, boss;
static Guppy::Job job;
static void *job_arg;

static void worker_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    job(job_arg, 0);
    xTaskNotifyGive(boss);
  }
}

static void both_cores(Guppy::Job fn, void *arg) {
  if (screen_address()) screen_tick();  // пока Тихон думает, огонь горит
  job = fn; job_arg = arg;
  boss = xTaskGetCurrentTaskHandle();
  xTaskNotifyGive(worker);
  fn(arg, 1);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

struct Stats { int prompt = 0, made = 0; bool cut = false; unsigned read_ms = 0; float tok_s = 0; };

// emit(текст, длина) -> false, если слушатель ушёл. false = вопрос не влез.
template <class Start, class Emit>
static bool generate(const History &h, const char *q, float temp, Stats &st, Start start, Emit emit) {
  const int n = st.prompt = g.encodeTalk(h, q, tokens, g.context() - (g.russian() ? Guppy::kRoom : 16));
  if (n < 0) return false;
  if (!start()) return true;
  stove.think();
  const uint32_t t0 = millis();
  float *l = g.prompt(tokens, n);
  const uint32_t t1 = millis();
  bool first = true;
  Speech speech;
  auto both = [&](const char *s, int k) { stove.say(s, k); return emit(s, k); };
  st.cut = true;
  for (int pos = n;; pos++) {
    const int tok = g.sample(l, temp, 50);
    st.made++;
    if (tok < 3) { st.cut = false; break; }
    int len;
    const char *s = g.text(tok, &len);
    if (first && len && *s == ' ') { s++; len--; }
    first = false;
    if (len && !(g.russian() ? speech.feed(s, len, both) : emit(s, len))) break;
    if (pos >= g.context()) break;
    if (screen_address()) screen_tick();
    l = g.forward(&tok, 1, pos);
    delay(1);
  }
  stove.done(millis());
  st.read_ms = t1 - t0;
  if (st.made > 1) board.tok_s = st.tok_s = (st.made - 1) * 1000.0f / max<uint32_t>(1, millis() - t1);
  return true;
}

#ifdef SELFTEST
static const uint32_t *model_words;
#include "bench.h"
#endif

static History usb_talk;  // разговор по USB; по сети прошлые реплики присылает страница

static void answer(const char *q) {
  Stats st;
  String said;
  if (!generate(usb_talk, q, temperature, st, [] { return true; },
                [&](const char *s, int n) { io.write((const uint8_t *)s, n); said.concat(s, n); return true; })) {
    io.println("(слишком длинный вопрос)");
    return;
  }
  if (said.length()) usb_talk.add(q, said.c_str());
  io.printf("\n[вопрос %d ток., %u мс | ответ %d ток., %.1f ток/с | свободно %u, минимум %u]\n", st.prompt, st.read_ms, st.made, st.tok_s,
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

static void answer(WebJob *j) {
  WebReply r(j);
  Stats st;
  bool alive = true;
  if (!generate(j->history, j->question, j->temperature, st, [&] { return alive = r.start(); },
                [&](const char *s, int n) { return alive = r.text(s, n); }))
    r.tooLong();
  else if (alive) r.finish(st.prompt, st.made, st.cut, st.read_ms, st.tok_s);
}

static void handle(String &line) {
  line.trim();
  if (line.startsWith("/temp ")) {
    temperature = constrain(line.substring(6).toFloat(), 0.0f, 2.0f);
    io.printf("temp=%.2f\n", temperature);
  } else if (line == "/new") { usb_talk.clear(); io.println("Начинаем сначала"); }
  else if (line == "/wifi") web_print_status(io);
  else if (line == "/screen") {
    if (screen_address()) io.printf("Экран найден: адрес 0x%02X%s\n", screen_address(), screen_swapped() ? ", SDA и SCL перепутаны, но так тоже работает" : "");
    else io.println("Экрана нет. VCC - 3V3, GND - GND, SDA - D21, SCL - D22");
  }
#ifdef SELFTEST
  else if (line == "/drop") web_drop();
  else if (line == "/bench") bench(model_words);
  else if (line.startsWith("/http ")) {
    struct H { static void run(void *a) { web_selftest(((String *)a)->c_str(), io); delete (String *)a; vTaskDelete(nullptr); } };
    xTaskCreatePinnedToCore(H::run, "test", 3072, new String(line.substring(6)), 2, nullptr, 1);
  }
#endif
  else if (line == "/forget") { io.println("Забываю домашний Wi-Fi, перезагружаюсь"); web_forget(); }
  else if (line.startsWith("/")) io.println("/new, /temp 0..2, /wifi, /screen, /forget");
  else answer(line.c_str());
}

static void halt(const char *why) {
  for (int i = 0; i < 3; i++) { io.printf("Cannot start: %s\n", why); delay(3000); }
  ESP.restart();  // сбой мог быть разовым
}

void setup() {
  Serial.setRxBufferSize(1024);
  Serial.begin(115200);
  delay(300);
  pinMode(0, INPUT_PULLUP);
  if (!web_wifi_begin()) halt("Wi-Fi failed");
  screen_begin();
  io.printf("\nFree heap with Wi-Fi: %u + %u words-only, largest %u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
            (unsigned)(heap_caps_get_free_size(MALLOC_CAP_32BIT) - heap_caps_get_free_size(MALLOC_CAP_8BIT)),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  const esp_partition_t *p = esp_partition_find_first((esp_partition_type_t)0x40, ESP_PARTITION_SUBTYPE_ANY, "model");
  if (!p) halt("no model partition");
  const void *blob;
  esp_partition_mmap_handle_t mh;
  if (esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &blob, &mh) != ESP_OK) halt("mmap failed");
  if (xTaskCreatePinnedToCore(worker_task, "worker", 3072, nullptr, 1, &worker, 0) != pdPASS) halt("no RAM for worker");
  if (!web_server_begin()) halt("web server failed");
  // Берём самый длинный контекст, при котором остаётся запас памяти.
  int ctx = 128;
  for (;; ctx -= 8) {
    if (ctx < 48) halt(g.error());
    if (g.begin((const uint8_t *)blob, p->size, ctx)) {
      if (heap_caps_get_free_size(MALLOC_CAP_8BIT) > kReserve) break;
      g.end();
    }
  }
  tokens = (int *)malloc(g.context() * sizeof(int));
  if (!tokens) halt("no RAM for tokens");
  g.parallel = both_cores;
  g.seed(esp_random());
  io.printf("%s ready: ctx %d, RAM %u, free heap %u\n", g.russian() ? "Domovoy" : "GuppyLM", g.context(), (unsigned)g.ramUsed(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
  heap_caps_monitor_local_minimum_free_size_start();  // подбор контекста не считаем
#ifdef SELFTEST
  model_words = (const uint32_t *)blob;
#endif
  board.context = g.context();
  board.model_bytes = ((const uint32_t *)blob)[8];
  web_print_status(io);
  prompt();
}

void loop() {
  static String line;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == 0x10) { io.framed = true; line = ""; prompt(); }
    else if (c == '\r' || c == '\n') {
      if (line.length()) { if (!io.framed) io.println(); handle(line); line = ""; prompt(); }
    } else if (line.length() < 380) { line += c; if (!io.framed) io.write(c); }
  }
  if (WebJob *j = web_next_job()) answer(j);
  web_loop();
  static uint32_t noted;
  if (millis() - noted > 500) {
    char b[112];
    web_note(b, sizeof(b));
    stove.note(b);
    noted = millis();
  }
  screen_tick();
  // Кнопка BOOT, 3 секунды: забыть домашнюю сеть
  static uint32_t pressed;
  if (digitalRead(0)) pressed = millis();
  else if (millis() - pressed > 3000) web_forget();
  delay(5);
}
