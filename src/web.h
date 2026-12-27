// Wi-Fi, страница чата и API в формате OpenAI.
#pragma once
#include <esp_http_server.h>

#include "json.h"

struct WebJob {  // вопрос из сети; отвечает на него главный цикл
  httpd_req_t *req;
  char question[JsonReader::kStr];
  History history;
  float temperature;
  bool stream;
};

struct BoardInfo { int context; unsigned model_bytes; float tok_s; };
extern BoardInfo board;

bool web_wifi_begin();       // до загрузки модели: радио забирает память первым
bool web_server_begin();
WebJob *web_next_job();      // nullptr, если вопросов нет
void web_loop();             // переподключение; звать часто
void web_forget();
#ifdef SELFTEST
void web_drop();
#endif           // забыть домашнюю сеть и перезагрузиться
void web_print_status(Print &out);
void web_note(char *b, size_t cap);  // что показать на экране: как подключиться или где Тихон живёт; "" - нечего
#ifdef SELFTEST
void web_selftest(const char *request, Print &out);  // "GET /путь" или "POST /путь {json}"
#endif

// Ответ на WebJob. false = клиент ушёл, считать дальше незачем.
class WebReply {
 public:
  explicit WebReply(WebJob *j);
  ~WebReply();
  void tooLong();
  bool start();
  bool text(const char *s, int n);
  void finish(int prompt_tokens, int tokens, bool cut, unsigned read_ms, float tok_s);

 private:
  bool send(const char *s, int n = -1);
  bool chunk(const char *s, int n);
  WebJob *j_;
  String all_;
  char hold_[4];
  int held_ = 0;
  unsigned id_;
};
