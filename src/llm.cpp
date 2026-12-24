#include "llm.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#ifdef ARDUINO
#include <Arduino.h>
#define HOT IRAM_ATTR  // горячие функции держим в RAM, чтобы не делить кэш flash с весами
#else
#define HOT
#endif

// ---------- арифметика ----------

// float -> int16, возвращает масштаб: x ~= q * scale
static float HOT quant16(const float *x, int16_t *q, int n) {
  float m = 0;
  for (int i = 0; i < n; i++) { float a = fabsf(x[i]); if (a > m) m = a; }
  if (m == 0) { memset(q, 0, n * sizeof(*q)); return 0; }
  const float inv = 32000.0f / m;
  for (int i = 0; i < n; i++) q[i] = (int16_t)(x[i] * inv + (x[i] >= 0 ? 0.5f : -0.5f));
  return m / 32000.0f;
}

static float HOT quant8(const float *x, int8_t *q, int n) {
  float m = 0;
  for (int i = 0; i < n; i++) { float a = fabsf(x[i]); if (a > m) m = a; }
  if (m == 0) { memset(q, 0, n); return 0; }
  const float inv = 127.0f / m;
  for (int i = 0; i < n; i++) q[i] = (int8_t)(x[i] * inv + (x[i] >= 0 ? 0.5f : -0.5f));
  return m / 127.0f;
}

// Сумма не переполняет int32, пока n <= 512 (проверяется в begin).
static inline int32_t dot(const int8_t *w, const int16_t *x, int n) {
  int32_t s = 0;
  int i = 0;
  for (; i + 4 <= n; i += 4)
    s += w[i] * x[i] + w[i + 1] * x[i + 1] + w[i + 2] * x[i + 2] + w[i + 3] * x[i + 3];
  for (; i < n; i++) s += w[i] * x[i];
  return s;
}

static void HOT matmul(float *out, const int16_t *x, float xs, const QMat &m, int cols, int rows) {
  const int8_t *w = m.w;
  for (int r = 0; r < rows; r++, w += cols) out[r] = (float)dot(w, x, cols) * (xs * m.scale[r]);
}

static void rmsnorm(float *o, const float *x, const float *w, int n) {
  float ss = 0;
  for (int i = 0; i < n; i++) ss += x[i] * x[i];
  ss = 1.0f / sqrtf(ss / n + 1e-5f);
  for (int i = 0; i < n; i++) o[i] = w[i] * (ss * x[i]);
}

static void softmax(float *x, int n) {
  float m = x[0], sum = 0;
  for (int i = 1; i < n; i++) if (x[i] > m) m = x[i];
  for (int i = 0; i < n; i++) { x[i] = expf(x[i] - m); sum += x[i]; }
  const float inv = 1.0f / sum;
  for (int i = 0; i < n; i++) x[i] *= inv;
}

// ---------- загрузка ----------

bool Llm::fail(const char *m) { end(); err_ = m; return false; }

void *Llm::alloc(size_t n) {
  if (n_alloc_ >= (int)(sizeof(allocs_) / sizeof(*allocs_))) return nullptr;
  void *p = calloc(1, n);
  if (p) { allocs_[n_alloc_++] = p; ram_ += n; }
  return p;
}

void Llm::end() {
  while (n_alloc_ > 0) free(allocs_[--n_alloc_]);
  ram_ = 0;
  ctx_ = 0;
}

bool Llm::begin(const uint8_t *blob, size_t size, int max_ctx) {
  end();
  err_ = "";
  const size_t kHead = 4 + sizeof(LlmConfig) + 4;
  if ((uintptr_t)blob & 3) return fail("blob is not 4-byte aligned");
  if (size < kHead || memcmp(blob, "TLM1", 4)) return fail("bad model header");
  memcpy(&c_, blob + 4, sizeof(c_));
  int32_t shared;
  memcpy(&shared, blob + 4 + sizeof(c_), 4);
  if (c_.dim < 2 || c_.dim > 512 || c_.hidden < 1 || c_.hidden > 512 || c_.layers < 1 ||
      c_.layers > kMaxLayers || c_.heads < 1 || c_.kv_heads < 1 || c_.dim % c_.heads ||
      c_.heads % c_.kv_heads || c_.vocab < 4 || c_.vocab > 65535 || c_.seq_len < 1)
    return fail("unsupported model shape");
  hs_ = c_.dim / c_.heads;
  if (hs_ % 2) return fail("odd head size");
  kvd_ = hs_ * c_.kv_heads;

  size_t off = kHead;
  bool ok = true;
  auto take = [&](size_t n) -> const uint8_t * {
    n = (n + 3) & ~(size_t)3;
    if (!ok || n > size - off) { ok = false; return nullptr; }
    const uint8_t *p = blob + off;
    off += n;
    return p;
  };
  auto vec = [&](int n) { return (const float *)take(n * sizeof(float)); };
  auto mat = [&](int rows, int cols) {
    QMat m;
    m.scale = vec(rows);
    m.w = (const int8_t *)take((size_t)rows * cols);
    return m;
  };
  emb_ = mat(c_.vocab, c_.dim);
  for (int i = 0; i < c_.layers; i++) {
    Layer &l = l_[i];
    l.rms_att = vec(c_.dim);
    l.wq = mat(c_.dim, c_.dim);
    l.wk = mat(kvd_, c_.dim);
    l.wv = mat(kvd_, c_.dim);
    l.wo = mat(c_.dim, c_.dim);
    l.rms_ffn = vec(c_.dim);
    l.w1 = mat(c_.hidden, c_.dim);
    l.w2 = mat(c_.dim, c_.hidden);
    l.w3 = mat(c_.hidden, c_.dim);
  }
  rms_final_ = vec(c_.dim);
  cls_ = shared ? emb_ : mat(c_.vocab, c_.dim);
  if (!ok) return fail("model file is truncated");

  ctx_ = max_ctx < c_.seq_len ? max_ctx : c_.seq_len;
  if (ctx_ < 1) return fail("empty context");
  const int wide = std::max(c_.dim, c_.hidden);
  bool mem = true;
  auto floats = [&](int n) { float *p = (float *)alloc(n * sizeof(float)); mem &= p != nullptr; return p; };
  x_ = floats(c_.dim); xb_ = floats(c_.dim); xb2_ = floats(c_.dim);
  h1_ = floats(c_.hidden); h2_ = floats(c_.hidden);
  q_ = floats(c_.dim); kf_ = floats(kvd_); vf_ = floats(kvd_);
  att_ = floats(ctx_); logits_ = floats(c_.vocab); freq_ = floats(hs_ / 2);
  xq_ = (int16_t *)alloc(wide * sizeof(int16_t));
  tok_ = (const char **)alloc(c_.vocab * sizeof(char *));
  tok_len_ = (uint8_t *)alloc(c_.vocab);
  tok_score_ = floats(c_.vocab);
  order_ = (uint16_t *)alloc(c_.vocab * sizeof(uint16_t));
  mem &= xq_ && tok_ && tok_len_ && order_;
  // KV-кэш отдельными кусками на слой: на ESP32 нет одного большого свободного блока.
  for (int i = 0; mem && i < c_.layers; i++) {
    l_[i].k = (int8_t *)alloc(ctx_ * kvd_);
    l_[i].v = (int8_t *)alloc(ctx_ * kvd_);
    l_[i].k_scale = floats(ctx_);
    l_[i].v_scale = floats(ctx_);
    mem &= l_[i].k && l_[i].v;
  }
  if (!mem) return fail("not enough RAM, reduce the context");
  for (int i = 0; i < hs_ / 2; i++) freq_[i] = 1.0f / powf(10000.0f, 2.0f * i / hs_);

  // Словарь: float score, uint8 len, байты.
  for (int i = 0; i < c_.vocab; i++) {
    if (size - off < 5) return fail("vocabulary is truncated");
    memcpy(&tok_score_[i], blob + off, 4);
    tok_len_[i] = blob[off + 4];
    off += 5;
    if (size - off < tok_len_[i]) return fail("vocabulary is truncated");
    tok_[i] = (const char *)blob + off;
    off += tok_len_[i];
  }
  return true;
}

// ---------- трансформер ----------

float *HOT Llm::forward(int token, int pos) {
  const int D = c_.dim, H = c_.hidden, rep = c_.heads / c_.kv_heads;
  const int8_t *e = emb_.w + token * D;
  for (int i = 0; i < D; i++) x_[i] = e[i] * emb_.scale[token];
  const float inv_sqrt = 1.0f / sqrtf((float)hs_);

  float rc[256], rs[256];
  for (int i = 0; i < hs_ / 2; i++) { rc[i] = cosf(pos * freq_[i]); rs[i] = sinf(pos * freq_[i]); }
  auto rope = [&](float *v, int n) {
    for (int i = 0; i < n; i += 2) {
      const int j = (i % hs_) / 2;
      const float a = v[i], b = v[i + 1];
      v[i] = a * rc[j] - b * rs[j];
      v[i + 1] = a * rs[j] + b * rc[j];
    }
  };

  for (int n = 0; n < c_.layers; n++) {
    Layer &l = l_[n];
    rmsnorm(xb_, x_, l.rms_att, D);
    float s = quant16(xb_, xq_, D);
    matmul(q_, xq_, s, l.wq, D, D);
    matmul(kf_, xq_, s, l.wk, D, kvd_);
    matmul(vf_, xq_, s, l.wv, D, kvd_);
    rope(q_, D);
    rope(kf_, kvd_);
    l.k_scale[pos] = quant8(kf_, l.k + pos * kvd_, kvd_);
    l.v_scale[pos] = quant8(vf_, l.v + pos * kvd_, kvd_);

    const float qs = quant16(q_, xq_, D) * inv_sqrt;
    for (int h = 0; h < c_.heads; h++) {
      const int16_t *q = xq_ + h * hs_;
      const int ko = (h / rep) * hs_;
      const int8_t *k = l.k + ko;
      for (int t = 0; t <= pos; t++, k += kvd_) att_[t] = (float)dot(k, q, hs_) * (qs * l.k_scale[t]);
      softmax(att_, pos + 1);
      float *o = xb_ + h * hs_;
      memset(o, 0, hs_ * sizeof(float));
      const int8_t *v = l.v + ko;
      for (int t = 0; t <= pos; t++, v += kvd_) {
        const float a = att_[t] * l.v_scale[t];
        for (int i = 0; i < hs_; i++) o[i] += a * v[i];
      }
    }
    s = quant16(xb_, xq_, D);
    matmul(xb2_, xq_, s, l.wo, D, D);
    for (int i = 0; i < D; i++) x_[i] += xb2_[i];

    rmsnorm(xb_, x_, l.rms_ffn, D);
    s = quant16(xb_, xq_, D);
    matmul(h1_, xq_, s, l.w1, D, H);
    matmul(h2_, xq_, s, l.w3, D, H);
    for (int i = 0; i < H; i++) h1_[i] *= h2_[i] / (1.0f + expf(-h1_[i]));  // SwiGLU
    s = quant16(h1_, xq_, H);
    matmul(xb2_, xq_, s, l.w2, H, D);
    for (int i = 0; i < D; i++) x_[i] += xb2_[i];
  }
  rmsnorm(xb_, x_, rms_final_, D);
  const float s = quant16(xb_, xq_, D);
  matmul(logits_, xq_, s, cls_, D, c_.vocab);
  return logits_;
}

// ---------- токенизатор ----------

int Llm::find(const char *s, int len) const {
  for (int i = 0; i < c_.vocab; i++)
    if (tok_len_[i] == len && tok_[i][0] == s[0] && !memcmp(tok_[i], s, len)) return i;
  return -1;
}

int Llm::encode(const char *text, int *out, int max_tokens) {
  int n = 0;
  auto push = [&](int t) { if (n >= max_tokens) return false; out[n++] = t; return true; };
  if (!push(1)) return -1;  // BOS
  if (*text) { int sp = find(" ", 1); if (sp >= 0 && !push(sp)) return -1; }
  for (const char *p = text; *p;) {
    int len = 1;
    while (len < 4 && ((uint8_t)p[len] & 0xC0) == 0x80) len++;
    int id = find(p, len);
    if (id >= 0) { if (!push(id)) return -1; }
    else for (int i = 0; i < len; i++) {  // неизвестный символ: побайтовые токены
      int b = (uint8_t)p[i] + 3;
      if (!push(b < c_.vocab ? b : 0)) return -1;
    }
    p += len;
  }
  char buf[512];
  for (;;) {  // жадно склеиваем лучшую пару
    float best = -1e10f; int bi = -1, bt = -1;
    for (int i = 1; i + 1 < n; i++) {
      const int a = tok_len_[out[i]], b = tok_len_[out[i + 1]];
      memcpy(buf, tok_[out[i]], a);
      memcpy(buf + a, tok_[out[i + 1]], b);
      if (a + b == 0) continue;
      const int id = find(buf, a + b);
      if (id >= 0 && tok_score_[id] > best) { best = tok_score_[id]; bi = i; bt = id; }
    }
    if (bi < 0) return n;
    out[bi] = bt;
    memmove(out + bi + 1, out + bi + 2, (n - bi - 2) * sizeof(int));
    n--;
  }
}

int Llm::decode(int prev, int token, char *buf, int cap) const {
  const char *s = tok_[token];
  int len = tok_len_[token];
  if (prev == 1 && len && s[0] == ' ') { s++; len--; }
  if (len == 6 && !memcmp(s, "<0x", 3) && s[5] == '>') {
    const char hex[3] = {s[3], s[4], 0};
    if (cap < 1) return 0;
    buf[0] = (char)strtol(hex, nullptr, 16);
    return 1;
  }
  if (len > cap) len = cap;
  memcpy(buf, s, len);
  return len;
}

// ---------- выбор токена ----------

int Llm::sample(float *p, float temperature, float top_p) {
  const int V = c_.vocab;
  if (temperature <= 0) return (int)(std::max_element(p, p + V) - p);
  for (int i = 0; i < V; i++) p[i] /= temperature;
  softmax(p, V);
  rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
  const float r = (rng_ >> 8) / 16777216.0f;
  for (int i = 0; i < V; i++) order_[i] = i;
  std::sort(order_, order_ + V, [p](uint16_t a, uint16_t b) { return p[a] > p[b]; });
  float sum = 0;
  int n = 0;
  while (n < V) { sum += p[order_[n++]]; if (sum >= top_p) break; }
  float c = 0;
  for (int i = 0; i < n; i++) { c += p[order_[i]]; if (r * sum < c) return order_[i]; }
  return order_[n - 1];
}
