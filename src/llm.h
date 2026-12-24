// Маленький int8-движок для моделей llama2.c. Не зависит от Arduino: собирается и на Mac.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct QMat {              // матрица int8, у каждой строки свой масштаб
  const float *scale;
  const int8_t *w;
};

struct LlmConfig {
  int32_t dim, hidden, layers, heads, kv_heads, vocab, seq_len;
};

class Llm {
 public:
  // blob должен быть выровнен на 4 байта и жить всё время работы (на ESP32 он во flash).
  // max_ctx ограничивает контекст, а с ним и расход RAM.
  bool begin(const uint8_t *blob, size_t size, int max_ctx);
  void end();
  const char *error() const { return err_; }
  const LlmConfig &config() const { return c_; }
  int context() const { return ctx_; }
  size_t ramUsed() const { return ram_; }

  float *forward(int token, int pos);  // logits (vocab)
  int encode(const char *text, int *out, int max_tokens);  // с BOS в начале; -1 = не влезло
  // Текст токена. Возвращает длину, байты кладёт в buf (без завершающего нуля).
  int decode(int prev, int token, char *buf, int cap) const;
  int sample(float *logits, float temperature, float top_p);
  void seed(uint32_t s) { rng_ = s ? s : 1; }

 private:
  static const int kMaxLayers = 16;
  struct Layer {
    const float *rms_att, *rms_ffn;
    QMat wq, wk, wv, wo, w1, w2, w3;
    int8_t *k, *v;             // KV-кэш (ctx, kv_dim)
    float *k_scale, *v_scale;  // (ctx)
  };
  void *alloc(size_t n);
  bool fail(const char *m);
  int find(const char *s, int len) const;

  LlmConfig c_ = {};
  int ctx_ = 0, hs_ = 0, kvd_ = 0, n_alloc_ = 0;
  size_t ram_ = 0;
  uint32_t rng_ = 1;
  const char *err_ = "";
  Layer l_[kMaxLayers] = {};
  QMat emb_ = {}, cls_ = {};
  const float *rms_final_ = nullptr;
  void *allocs_[128] = {};
  float *x_, *xb_, *xb2_, *h1_, *h2_, *q_, *kf_, *vf_, *att_, *logits_, *freq_;
  int16_t *xq_;
  const char **tok_ = nullptr;
  uint8_t *tok_len_ = nullptr;
  float *tok_score_ = nullptr;
  uint16_t *order_ = nullptr;
};
