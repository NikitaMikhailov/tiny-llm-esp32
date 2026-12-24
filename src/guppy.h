// Движок GuppyLM (GPT-подобная модель, веса из 3, 4, 6 или 8 уровней прямо из flash, KV-кэш в 3 битах).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "history.h"

class Guppy {
 public:
  // Выполняет fn(arg, 0) и fn(arg, 1); на ESP32 - на двух ядрах.
  typedef void (*Job)(void *arg, int part);
  void (*parallel)(Job fn, void *arg) = nullptr;

  bool begin(const uint8_t *blob, size_t size, int max_ctx);
  void end();
  const char *error() const { return err_; }
  int context() const { return ctx_; }
  int vocab() const { return V; }
  size_t ramUsed() const { return ram_; }
  bool russian() const { return russian_; }  // домовой: свой формат разговора

  static const int kMaxQuestion = 48;  // домовой слышит столько последних токенов вопроса
  static const int kRoom = 36;          // а столько места в контексте оставляем на его ответ (ROOM в train.py)
  static const int kBatch = 3;  // столько токенов вопроса считаем за одно чтение весов
  // n <= kBatch токенов подряд; возвращает вероятности после последнего
  float *forward(const int *tokens, int n, int pos, bool need_logits = true);
  float *prompt(const int *tokens, int n);  // весь вопрос; общее с прошлым разговором начало не пересчитывает
  int encodeChat(const char *question, int *out, int cap) const;  // -1 = не влезло
  int encodeTalk(const History &h, const char *question, int *out, int cap) const;  // то же с прошлыми репликами; в out должно быть cap + kRoom мест
  const char *text(int token, int *len) const;
  int sample(float *logits, float temperature, int top_k);
  void seed(uint32_t s) { rng_ = s ? s : 1; }

#ifdef SELFTEST
  bool profile = false;
  uint32_t prof[6];
#endif

  struct Mat { int rows, cols, levels; int32_t book[16]; const float *scale; const uint32_t *w; };

 private:
  static const int kMaxLayers = 12, kMaxHeads = 16, kMaxCtx = 128;
  struct Layer {
    const float *n1g, *n1b, *n2g, *n2b, *qkv_b, *out_b, *up_b, *down_b;
    Mat qkv, out, up, down;
    // K и V по 3 бита, кусками по 8 позиций: так заполняется раздробленная память.
    // Доступ только словами: первые куски попадают в IRAM.
    uint32_t *k[kMaxCtx / 8], *v[kMaxCtx / 8];
    uint8_t *ks, *vs;   // масштабы (ctx, NH) в логарифмической шкале
  };
  void *alloc(size_t n, bool words = false);
  bool fail(const char *m);
  void linear(float *const *out, float *const *x, const Mat &m, const float *bias, int n);
  void attention(Layer &l, const float *y, float *out, int16_t *xq, int pos, float isq, int hb);
  void encodeText(const char *s, int *out, int &cnt, int cap) const;
  void encodePart(const char *s, int n, int *out, int &cnt, int cap) const;

  int D = 0, H = 0, L = 0, NH = 0, V = 0, S = 0, hs_ = 0, ctx_ = 0, n_merges_ = 0, n_alloc_ = 0;
  size_t ram_ = 0;
  bool russian_ = false;
  uint32_t rng_ = 1;
  const char *err_ = "";
  Layer l_[kMaxLayers] = {};
  Mat emb_ = {};
  const float *ng_ = nullptr, *nb_ = nullptr, *pos_scale_ = nullptr;
  const int8_t *pos_ = nullptr;
  const uint16_t *merges_ = nullptr, *byte_id_ = nullptr;
  const uint32_t *text_off_ = nullptr;
  const char *text_ = nullptr;
  void *allocs_[256] = {};
  float *x_[kBatch], *xb_[kBatch], *y_[kBatch], *att_, *logits_, *exp_;
  int16_t *xq_[kBatch];
  uint16_t *seen_;  // какие токены уже лежат в KV-кэше
  int seen_n_ = 0;
};
