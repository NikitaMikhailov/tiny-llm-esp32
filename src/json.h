// Потоковый разбор JSON: тело запроса любой длины не держим в памяти. Работает и на Mac (test/test_net.cpp).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "history.h"

class JsonReader {
 public:
  static const int kStr = 400;
  virtual ~JsonReader() {}
  // path: "messages[].content". cut = строка не влезла в kStr.
  virtual void value(const char *path, const char *s, bool is_string, bool cut) = 0;
  virtual void close(const char *path) {}

  void feed(const char *p, size_t n) { while (n-- && !bad_) step(*p++); }
  bool ok() const { return !bad_ && depth_ == 0 && seen_ && st_ == VALUE_END; }

 private:
  enum St { VALUE, VALUE_END, KEY, COLON, STR, SCALAR } st_ = VALUE;
  static const int kDepth = 12;
  struct Level { bool arr; uint8_t base; } lv_[kDepth];  // base - длина пути самого контейнера
  int depth_ = 0;
  char path_[96] = "", s_[kStr];
  int n_ = 0, esc_ = 0, hex_ = 0;
  uint32_t uni_ = 0, high_ = 0;
  bool bad_ = false, seen_ = false, cut_ = false, is_key_ = false, may_close_ = false;

  void put(char c) { if (n_ < kStr - 1) s_[n_++] = c; else cut_ = true; }
  void putUtf8(uint32_t u) {
    if (!u) return;
    if (u < 0x80) put(u);
    else if (u < 0x800) { put(0xC0 | (u >> 6)); put(0x80 | (u & 63)); }
    else if (u < 0x10000) { put(0xE0 | (u >> 12)); put(0x80 | ((u >> 6) & 63)); put(0x80 | (u & 63)); }
    else { put(0xF0 | (u >> 18)); put(0x80 | ((u >> 12) & 63)); put(0x80 | ((u >> 6) & 63)); put(0x80 | (u & 63)); }
  }
  void begin(bool key) { st_ = STR; is_key_ = key; n_ = esc_ = 0; high_ = 0; cut_ = false; }
  void append(const char *t) {
    const size_t a = strlen(path_), b = strlen(t);
    if (a + b >= sizeof(path_)) { bad_ = true; return; }
    memcpy(path_ + a, t, b + 1);
  }
  void done(bool str) { s_[n_] = 0; seen_ = true; st_ = VALUE_END; value(path_, s_, str, cut_); }
  void push(bool arr) {
    if (depth_ >= kDepth) { bad_ = true; return; }
    lv_[depth_++] = {arr, (uint8_t)strlen(path_)};
    if (arr) append("[]");
    st_ = arr ? VALUE : KEY;
    may_close_ = true;
  }
  void pop(bool arr) {
    if (!depth_ || lv_[depth_ - 1].arr != arr) { bad_ = true; return; }
    path_[lv_[--depth_].base] = 0;
    close(path_);
    seen_ = true;
    st_ = VALUE_END;
  }
  void step(char c) {
    if (st_ == STR) return str(c);
    const bool ws = c == ' ' || c == '\n' || c == '\r' || c == '\t';
    if (st_ == SCALAR) {
      if (!ws && c != ',' && c != '}' && c != ']') { put(c); return; }
      done(false);
    }
    if (ws) return;
    const bool may = may_close_;
    may_close_ = false;
    switch (st_) {
      case VALUE:
        if (c == '{') push(false);
        else if (c == '[') push(true);
        else if (c == ']' && may) pop(true);
        else if (c == '"') begin(false);
        else if (c == '-' || (c >= '0' && c <= '9') || c == 't' || c == 'f' || c == 'n') { begin(false); st_ = SCALAR; put(c); }
        else bad_ = true;
        break;
      case KEY:
        if (c == '"') { path_[lv_[depth_ - 1].base] = 0; begin(true); }
        else if (c == '}' && may) pop(false);
        else bad_ = true;
        break;
      case COLON:
        if (c == ':') st_ = VALUE; else bad_ = true;
        break;
      case VALUE_END:
        if (!depth_) bad_ = true;
        else if (c == ',') st_ = lv_[depth_ - 1].arr ? VALUE : KEY;
        else if (c == '}' || c == ']') pop(c == ']');
        else bad_ = true;
        break;
      default: bad_ = true;
    }
  }
  void str(char c) {
    if (esc_ == 2) {
      const int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
      if (d < 0) { bad_ = true; return; }
      uni_ = uni_ * 16 + d;
      if (++hex_ < 4) return;
      esc_ = 0;
      if (uni_ >= 0xD800 && uni_ < 0xDC00) high_ = uni_;
      else if (uni_ >= 0xDC00 && uni_ < 0xE000) { if (high_) putUtf8(0x10000 + ((high_ - 0xD800) << 10) + uni_ - 0xDC00); high_ = 0; }
      else { high_ = 0; putUtf8(uni_); }
    } else if (esc_ == 1) {
      esc_ = 0;
      switch (c) {
        case 'n': put('\n'); break;
        case 't': put('\t'); break;
        case 'r': case 'b': case 'f': put(' '); break;
        case 'u': esc_ = 2; hex_ = 0; uni_ = 0; break;
        case '"': case '\\': case '/': put(c); break;
        default: bad_ = true;
      }
    } else if (c == '\\') esc_ = 1;
    else if ((uint8_t)c < 32) bad_ = true;
    else if (c != '"') put(c);
    else if (!is_key_) done(true);
    else {
      s_[n_] = 0;
      st_ = COLON;
      if (n_ > 24) strcpy(s_, "?");  // таких длинных ключей мы не ждём
      for (char *p = s_; *p; p++) if (*p == '.' || *p == '[') *p = '?';
      if (path_[0]) append(".");
      append(s_);
    }
  }
};

// Запрос в формате OpenAI: последний вопрос пользователя и пары "вопрос, ответ" до него.
class ChatRequest : public JsonReader {
 public:
  char question[kStr] = "";
  History history;
  float temperature = -1;
  bool stream = false, too_long = false;

  void value(const char *p, const char *s, bool str, bool cut) override {
    if (!strcmp(p, "stream")) stream = !str && !strcmp(s, "true");
    else if (!strcmp(p, "temperature") && !str && *s != 'n') temperature = strtof(s, nullptr);
    else if (!strcmp(p, "messages[].role")) { user_ = !strcmp(s, "user"); assistant_ = !strcmp(s, "assistant"); }
    else if (str && (!strcmp(p, "messages[].content") || !strcmp(p, "messages[].content[].text"))) {
      const size_t a = strlen(text_), b = strlen(s);
      if (cut || a + b >= sizeof(text_)) long_ = true;
      else memcpy(text_ + a, s, b + 1);
    }
  }
  void close(const char *p) override {
    if (strcmp(p, "messages[]")) return;
    if (user_) {
      if (question[0] && reply_[0] && !too_long) history.add(question, reply_);
      strcpy(question, text_); too_long = long_; reply_[0] = 0;
    } else if (assistant_ && !long_) strcpy(reply_, text_);
    user_ = assistant_ = long_ = false;
    text_[0] = 0;
  }

 private:
  char text_[kStr] = "", reply_[kStr] = "";
  bool user_ = false, assistant_ = false, long_ = false;
};

class WifiRequest : public JsonReader {
 public:
  char ssid[33] = "", password[65] = "";
  bool valid = true;
  void value(const char *p, const char *s, bool str, bool) override {
    if (!strcmp(p, "ssid") && str) copy(ssid, sizeof(ssid), s);
    else if (!strcmp(p, "password") && str) copy(password, sizeof(password), s);
  }

 private:
  void copy(char *to, size_t cap, const char *s) {
    if (strlen(s) >= cap) valid = false; else strcpy(to, s);
  }
};

// Пишет s как содержимое JSON-строки. Возвращает длину; хвост, который не влез, отбрасывается.
static inline int json_escape(char *out, int cap, const char *s, int n) {
  int k = 0;
  for (int i = 0; i < n && k < cap - 7; i++) {
    const uint8_t c = s[i];
    if (c == '"' || c == '\\') { out[k++] = '\\'; out[k++] = c; }
    else if (c < 32) k += snprintf(out + k, 7, "\\u%04x", c);
    else out[k++] = c;
  }
  out[k] = 0;
  return k;
}
