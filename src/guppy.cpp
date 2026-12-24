#include "guppy.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#ifdef ARDUINO
#include <Arduino.h>
#pragma GCC optimize("O2")  // остальная прошивка собирается по размеру
#define HOT IRAM_ATTR
#else
#define HOT
#endif

// ---------- ядра ----------

static float HOT quant16(const float *x, int16_t *q, int n) {
  float m = 0;
  for (int i = 0; i < n; i++) { const float a = fabsf(x[i]); if (a > m) m = a; }
  if (m == 0) { memset(q, 0, n * sizeof(*q)); return 0; }
  const float inv = 20000.0f / m;  // 768 * 127 * 20000 < 2^31
  for (int i = 0; i < n; i++) q[i] = (int16_t)(x[i] * inv + (x[i] >= 0 ? 0.5f : -0.5f));
  return m / 20000.0f;
}

// Умножение без умножений. Столбцы идут блоками, и для каждой пары (8 уровней) или тройки (6 уровней)
// столбцов заранее посчитаны суммы для всех сочетаний весов. Дальше каждая строка только складывает
// готовые числа из таблиц. Веса лежат блок за блоком, внутри блока - строка за строкой.
typedef int32_t __attribute__((may_alias)) acc_t;
static int32_t tables[2][16 * 64];  // своя у каждого ядра

struct MatJob {  // n токенов сразу: веса блока читаются из flash один раз, дальше они в кеше
  const Guppy::Mat *m;
  int16_t *const *x;
  float *const *out, xs[Guppy::kBatch];
  const float *bias;
  int batch;
};

static int block_cols(int levels) { return levels == 3 ? 20 : levels == 4 ? 16 : levels == 6 ? 12 : levels == 8 ? 32 : 0; }
// 3, 4 и 6 уровней: в байте 5, 4 или 3 веса, у каждого из 4 байтов слова своя таблица
static int table_size(int levels) { return levels == 3 ? 243 : levels == 4 ? 256 : 216; }

static void HOT rows_bytes(acc_t *o, const uint32_t *w, int n, const int32_t *T, int size) {
  const int32_t *A = T, *B = A + size, *C = B + size, *D = C + size;
  for (acc_t *e = o + n; o < e; o++) {
    const uint32_t g = *w++;
    *o += A[g & 255] + B[(g >> 8) & 255] + C[(g >> 16) & 255] + D[g >> 24];
  }
}

// 32 веса = 3 слова: по 5 пар в каждом, шестнадцатая пара разложена по верхним битам
static void HOT rows8(acc_t *o, const uint32_t *w, int n, const int32_t *T) {
  for (acc_t *e = o + n; o < e; o++, w += 3) {
    const uint32_t a = w[0], b = w[1], c = w[2];
    int32_t s = T[a & 63] + T[64 + ((a >> 6) & 63)] + T[128 + ((a >> 12) & 63)] + T[192 + ((a >> 18) & 63)] + T[256 + ((a >> 24) & 63)];
    s += T[320 + (b & 63)] + T[384 + ((b >> 6) & 63)] + T[448 + ((b >> 12) & 63)] + T[512 + ((b >> 18) & 63)] + T[576 + ((b >> 24) & 63)];
    s += T[640 + (c & 63)] + T[704 + ((c >> 6) & 63)] + T[768 + ((c >> 12) & 63)] + T[832 + ((c >> 18) & 63)] + T[896 + ((c >> 24) & 63)];
    *o += s + T[960 + ((a >> 30) | (b >> 30) << 2 | (c >> 30) << 4)];
  }
}

static void HOT build_tables(int32_t *T, const int16_t *x, int levels, const int32_t *book) {
  int32_t a[27];
  if (levels == 4) {
    for (int g = 0; g < 4; g++, x += 4) {
      for (int j = 0, n = 0; j < 4; j++) for (int i = 0; i < 4; i++) a[n++] = book[i] * x[0] + book[j] * x[1];
      for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++, T += 16) {
          const int32_t s = book[i] * x[2] + book[j] * x[3];
          for (int k = 0; k < 16; k += 4) { T[k] = s + a[k]; T[k + 1] = s + a[k + 1]; T[k + 2] = s + a[k + 2]; T[k + 3] = s + a[k + 3]; }
        }
    }
  } else if (levels == 3) {
    for (int g = 0; g < 4; g++, x += 5) {
      for (int k = 0, n = 0; k < 3; k++) for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) a[n++] = book[i] * x[0] + book[j] * x[1] + book[k] * x[2];
      for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++, T += 27) {
          const int32_t s = book[i] * x[3] + book[j] * x[4];
          for (int k = 0; k < 27; k += 3) { T[k] = s + a[k]; T[k + 1] = s + a[k + 1]; T[k + 2] = s + a[k + 2]; }
        }
    }
  } else if (levels == 6) {
    for (int g = 0; g < 4; g++, x += 3) {
      for (int i = 0; i < 6; i++) a[i] = book[i] * x[0];
      for (int k = 0; k < 6; k++)
        for (int j = 0; j < 6; j++, T += 6) {
          const int32_t s = book[k] * x[2] + book[j] * x[1];
          T[0] = s + a[0]; T[1] = s + a[1]; T[2] = s + a[2]; T[3] = s + a[3]; T[4] = s + a[4]; T[5] = s + a[5];
        }
    }
  } else {
    for (int g = 0; g < 16; g++, x += 2) {
      for (int i = 0; i < 8; i++) a[i] = book[i] * x[0];
      for (int j = 0; j < 8; j++) {
        const int32_t s = book[j] * x[1];
        for (int i = 0; i < 8; i++) *T++ = s + a[i];
      }
    }
  }
}

static void HOT mat_part(void *arg, int part) {
  const MatJob &j = *(const MatJob *)arg;
  const Guppy::Mat &m = *j.m;
  const int half = m.rows / 2, r0 = part ? half : 0, n = part ? m.rows - half : half;
  const int bc = block_cols(m.levels), step = m.levels == 8 ? 3 : 1;
  int32_t *T = tables[part];
  for (int t = 0; t < j.batch; t++) memset(j.out[t] + r0, 0, n * sizeof(float));
  const uint32_t *w = m.w + r0 * step;
  for (int c = 0; c < m.cols; c += bc, w += m.rows * step)
    for (int t = 0; t < j.batch; t++) {
      acc_t *acc = (acc_t *)(j.out[t] + r0);
      build_tables(T, j.x[t] + c, m.levels, m.book);
      if (m.levels == 8) rows8(acc, w, n, T); else rows_bytes(acc, w, n, T, table_size(m.levels));
    }
  for (int t = 0; t < j.batch; t++) {
    float *o = j.out[t] + r0;
    const acc_t *acc = (const acc_t *)o;
    for (int r = 0; r < n; r++) {
      const int32_t s = acc[r];
      o[r] = (float)s * (j.xs[t] * m.scale[r0 + r]) + (j.bias ? j.bias[r0 + r] : 0);
    }
  }
}

void HOT Guppy::linear(float *const *out, float *const *x, const Mat &m, const float *bias, int n) {
  MatJob j = {&m, xq_, out, {}, bias, n};
  for (int t = 0; t < n; t++) j.xs[t] = quant16(x[t], xq_[t], m.cols);
  if (parallel) parallel(mat_part, &j);
  else { mat_part(&j, 0); mat_part(&j, 1); }
}

static void layernorm(float *o, const float *x, const float *g, const float *b, int n) {
  float mean = 0, var = 0;
  for (int i = 0; i < n; i++) mean += x[i];
  mean /= n;
  for (int i = 0; i < n; i++) { const float d = x[i] - mean; var += d * d; }
  const float inv = 1.0f / sqrtf(var / n + 1e-5f);
  for (int i = 0; i < n; i++) o[i] = g[i] * ((x[i] - mean) * inv) + b[i];
}

static void softmax(float *x, int n) {
  float m = x[0], sum = 0;
  for (int i = 1; i < n; i++) if (x[i] > m) m = x[i];
  for (int i = 0; i < n; i++) { x[i] = expf(x[i] - m); sum += x[i]; }
  for (int i = 0; i < n; i++) x[i] /= sum;
}

// Вектор головы -> 3 бита (-3..3, хранится +4) и номер масштаба. 32 числа = 3 слова.
static uint8_t HOT quant3(const float *x, uint32_t *q, int n, const float *exp_tab) {
  float m = 0;
  for (int i = 0; i < n; i++) { const float a = fabsf(x[i]); if (a > m) m = a; }
  int e = m > 0 ? (int)ceilf(log2f(m / 3) * 16) + 200 : 0;
  e = std::min(255, std::max(0, e));
  const float inv = 1.0f / exp_tab[e];
  for (int i = 0; i < n; i += 32, q += 3) {
    uint32_t o[4];
    for (int g = 0; g < 4; g++) {
      o[g] = 0;
      for (int j = 0; j < 8; j++) o[g] |= (uint32_t)std::min(7, std::max(1, (int)(x[i + g * 8 + j] * inv + 4.5f))) << (3 * j);
    }
    q[0] = o[0] | o[1] << 24; q[1] = o[1] >> 8 | o[2] << 16; q[2] = o[2] >> 16 | o[3] << 8;
  }
  return e;
}

// g-я восьмёрка из 32 чисел, 24 бита. volatile обязателен: иначе компилятор читает p[0] >> 24 одним байтом,
// а IRAM допускает только чтение словами, и плата падает с LoadStoreError.
static inline uint32_t oct(const volatile uint32_t *p, int g) {
  return g == 0 ? p[0] : g == 1 ? (p[0] >> 24) | (p[1] << 8) : g == 2 ? (p[1] >> 16) | (p[2] << 16) : p[2] >> 8;
}

// ---------- загрузка ----------

bool Guppy::fail(const char *m) { end(); err_ = m; return false; }

void *Guppy::alloc(size_t n, bool words) {
  if (n_alloc_ >= (int)(sizeof(allocs_) / sizeof(*allocs_))) return nullptr;
  void *p = nullptr;
#ifdef ARDUINO
  if (words) p = heap_caps_malloc(n, MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL);  // сначала пробует IRAM
#else
  if (words) p = malloc(n);
#endif
  if (!words) p = calloc(1, n);
  if (p) { allocs_[n_alloc_++] = p; ram_ += n; }
  return p;
}

void Guppy::end() {
  while (n_alloc_ > 0) free(allocs_[--n_alloc_]);
  ram_ = 0;
  ctx_ = seen_n_ = 0;
}

bool Guppy::begin(const uint8_t *blob, size_t size, int max_ctx) {
  end();
  err_ = "";
  int32_t h[8];
  if ((uintptr_t)blob & 3) return fail("blob is not aligned");
  if (size < 36 || (memcmp(blob, "GUP3", 4) && memcmp(blob, "DOM1", 4))) return fail("no model in flash");
  russian_ = !memcmp(blob, "DOM1", 4);
  memcpy(h, blob + 4, 32);
  D = h[0]; H = h[1]; L = h[2]; NH = h[3]; V = h[4]; S = h[5]; n_merges_ = h[6];
  if (h[7] < 36 || (size_t)h[7] > size) return fail("model is truncated");
  size = h[7];
  if (D < 32 || D > 768 || D % 32 || H < 32 || H > 1536 || H % 32 || L < 1 || L > kMaxLayers || NH < 1 ||
      NH > kMaxHeads || D % NH || (D / NH) % 32 || V < 4 || V > 65535 || S < 1 || S > 4096 || n_merges_ < 0 || n_merges_ > 65535)
    return fail("unsupported model shape");
  hs_ = D / NH;
  size_t off = 36;
  bool ok = true;
  auto take = [&](size_t n) -> const uint8_t * {
    n = (n + 3) & ~(size_t)3;
    if (!ok || n > size - off) { ok = false; return blob; }
    const uint8_t *p = blob + off;
    off += n;
    return p;
  };
  auto vec = [&](int n) { return (const float *)take((size_t)n * 4); };
  auto mat = [&](Mat &m, int rows, int cols) {
    m.rows = rows; m.cols = cols;
    m.levels = *(const int32_t *)take(4);
    const int8_t *b = (const int8_t *)take(16);
    if (!ok) return;
    for (int i = 0; i < 16; i++) m.book[i] = b[i];
    const int bc = block_cols(m.levels);
    int64_t top = 0;
    for (int i = 0; i < 16; i++) top = std::max(top, (int64_t)abs(m.book[i]));
    if (!bc || cols % bc || top * cols * 20000 >= INT32_MAX) { ok = false; return; }  // сумма обязана влезть в 32 бита
    m.scale = vec(rows);
    m.w = (const uint32_t *)take((size_t)rows * (cols / bc) * (m.levels == 8 ? 12 : 4));
  };
  mat(emb_, V, D);
  pos_scale_ = vec(S);
  pos_ = (const int8_t *)take((size_t)S * D);
  for (int i = 0; i < L && ok; i++) {
    Layer &l = l_[i];
    l.n1g = vec(D); l.n1b = vec(D);
    mat(l.qkv, 3 * D, D); l.qkv_b = vec(3 * D);
    mat(l.out, D, D); l.out_b = vec(D);
    l.n2g = vec(D); l.n2b = vec(D);
    mat(l.up, H, D); l.up_b = vec(H);
    mat(l.down, D, H); l.down_b = vec(D);
  }
  ng_ = vec(D); nb_ = vec(D);
  byte_id_ = (const uint16_t *)take(512);
  merges_ = (const uint16_t *)take((size_t)n_merges_ * 8);
  text_off_ = (const uint32_t *)take(((size_t)V + 1) * 4);
  if (!ok) return fail("model is truncated or corrupt");
  for (int i = 0; i < V; i++) if (text_off_[i] > text_off_[i + 1]) return fail("bad vocabulary");
  text_ = (const char *)take(text_off_[V]);
  for (int i = 0; ok && i < n_merges_; i++) if (merges_[i * 4 + 2] >= V) ok = false;
  for (int i = 0; ok && i < 256; i++) if (byte_id_[i] != 0xFFFF && byte_id_[i] >= V) ok = false;
  if (!ok) return fail("model is truncated or corrupt");

  ctx_ = std::min(std::min(max_ctx, S), (int)kMaxCtx);
  if (ctx_ < 1) return fail("empty context");
  bool mem = true;
  auto get = [&](size_t n, bool words = false) { void *p = alloc(n, words); mem = mem && p; return p; };
  for (int i = 0; i < L && mem; i++) {
    l_[i].ks = (uint8_t *)get(ctx_ * NH);
    l_[i].vs = (uint8_t *)get(ctx_ * NH);
  }
  if (mem) {
    const int ny = std::max(3 * D, H);
    att_ = (float *)get(ctx_ * 4); logits_ = (float *)get(V * 4); exp_ = (float *)get(256 * 4);
    seen_ = (uint16_t *)get(ctx_ * 2);
    for (int t = 0; t < kBatch; t++) {
      x_[t] = (float *)get(D * 4); xb_[t] = (float *)get(D * 4);
      xq_[t] = (int16_t *)get(std::max(D, H) * 2);
      // Пока читаем вопрос, вероятности не нужны: занимаем их место
      y_[t] = t && t * ny <= V ? logits_ + (t - 1) * ny : (float *)get(ny * 4);
    }
  }
  for (int i = 0; i < L * ((ctx_ + 7) / 8) * 2 && mem; i++) {
    Layer &l = l_[i / 2 % L];
    (i & 1 ? l.v : l.k)[i / 2 / L] = (uint32_t *)get(3 * D, true);  // 8 позиций по 3 бита
  }
  if (!mem) return fail("not enough RAM");
  for (int i = 0; i < 256; i++) exp_[i] = exp2f((i - 200) / 16.0f);
  return true;
}

#ifdef SELFTEST
#define PROF(i, x) do { const uint32_t t_ = micros(); x; if (profile) prof[i] += micros() - t_; } while (0)
#else
#define PROF(i, x) x
#endif

// ---------- трансформер ----------

static int code(const Guppy::Mat &m, int row, int col) {
  if (m.levels != 8) {
    const int bc = block_cols(m.levels), per = bc / 4;
    int g = m.w[(size_t)(col / bc) * m.rows + row] >> (col % bc / per * 8) & 255;
    for (int i = col % per; i > 0; i--) g /= m.levels;
    return g % m.levels;
  }
  const uint32_t *w = m.w + ((size_t)(col / 32) * m.rows + row) * 3;
  const int p = col % 32 / 2;
  const uint32_t pair = p == 15 ? (w[0] >> 30) | (w[1] >> 30) << 2 | (w[2] >> 30) << 4 : w[p / 5] >> (p % 5 * 6);
  return pair >> (col & 1) * 3 & 7;
}

float *HOT Guppy::forward(const int *tokens, int n, int pos, bool need_logits) {
  for (int t = 0; t < n; t++) {
    const int id = tokens[t], p = pos + t;
    const int8_t *pe = pos_ + (size_t)p * D;
    for (int i = 0; i < D; i++) x_[t][i] = emb_.book[code(emb_, id, i)] * emb_.scale[id] + pe[i] * pos_scale_[p];
    seen_[p] = id;
  }
  seen_n_ = pos + n;
  const float isq = 1.0f / sqrtf((float)hs_);
  const int hb = hs_ * 3 / 32;
  for (int li = 0; li < L; li++) {
    Layer &l = l_[li];
    for (int t = 0; t < n; t++) layernorm(xb_[t], x_[t], l.n1g, l.n1b, D);
    PROF(0, linear(y_, xb_, l.qkv, l.qkv_b, n));
#ifdef SELFTEST
    const uint32_t ta = micros();
#endif
    for (int t = 0; t < n; t++) attention(l, y_[t], xb_[t], xq_[t], pos + t, isq, hb);
#ifdef SELFTEST
    if (profile) prof[5] += micros() - ta;
#endif
    PROF(1, linear(y_, xb_, l.out, l.out_b, n));
    for (int t = 0; t < n; t++) {
      for (int i = 0; i < D; i++) x_[t][i] += y_[t][i];
      layernorm(xb_[t], x_[t], l.n2g, l.n2b, D);
    }
    PROF(2, linear(y_, xb_, l.up, l.up_b, n));
    for (int t = 0; t < n; t++) for (int i = 0; i < H; i++) if (y_[t][i] < 0) y_[t][i] = 0;
    PROF(3, linear(xb_, y_, l.down, l.down_b, n));
    for (int t = 0; t < n; t++) for (int i = 0; i < D; i++) x_[t][i] += xb_[t][i];
  }
  if (!need_logits) return nullptr;
  layernorm(xb_[0], x_[n - 1], ng_, nb_, D);
  PROF(4, linear(&logits_, xb_, emb_, nullptr, 1));
  return logits_;
}

float *Guppy::prompt(const int *tokens, int n) {
  int done = 0;  // начало, общее с прошлым разговором, уже лежит в KV-кэше
  while (done < n - 1 && done < seen_n_ && seen_[done] == tokens[done]) done++;
  float *out = nullptr;
  while (done < n) {
    const int k = std::min(n - done, (int)kBatch);
    out = forward(tokens + done, k, done, done + k == n);
    done += k;
  }
  return out;
}

// y: q, k, v одного токена; o: результат (D)
void HOT Guppy::attention(Layer &l, const float *y, float *out, int16_t *xq, int pos, float isq, int hb) {
  const float *k = y + D, *v = y + 2 * D;
  for (int h = 0; h < NH; h++) {
    l.ks[pos * NH + h] = quant3(k + h * hs_, l.k[pos >> 3] + ((pos & 7) * NH + h) * hb, hs_, exp_);
    l.vs[pos * NH + h] = quant3(v + h * hs_, l.v[pos >> 3] + ((pos & 7) * NH + h) * hb, hs_, exp_);
  }
  const float qs = quant16(y, xq, D) * isq;
  for (int h = 0; h < NH; h++) {
    const int16_t *q = xq + h * hs_;
    int32_t qsum = 0;
    for (int i = 0; i < hs_; i++) qsum += q[i];
    for (int t = 0; t <= pos; t++) {
      const uint32_t *p = l.k[t >> 3] + ((t & 7) * NH + h) * hb;
      int32_t s = -4 * qsum;
      const int16_t *u = q;
      for (int i = 0; i < hb; i += 3)
        for (int j = 0; j < 4; j++, u += 8) {
          const uint32_t g = oct(p + i, j);
          s += (int32_t)(g & 7) * u[0] + (int32_t)((g >> 3) & 7) * u[1] + (int32_t)((g >> 6) & 7) * u[2] +
               (int32_t)((g >> 9) & 7) * u[3] + (int32_t)((g >> 12) & 7) * u[4] + (int32_t)((g >> 15) & 7) * u[5] +
               (int32_t)((g >> 18) & 7) * u[6] + (int32_t)((g >> 21) & 7) * u[7];
        }
      att_[t] = (float)s * (qs * exp_[l.ks[t * NH + h]]);
    }
    softmax(att_, pos + 1);
    float *o = out + h * hs_, shift = 0;
    memset(o, 0, hs_ * sizeof(float));
    for (int t = 0; t <= pos; t++) {
      const uint32_t *p = l.v[t >> 3] + ((t & 7) * NH + h) * hb;
      const float a = att_[t] * exp_[l.vs[t * NH + h]];
      shift += 4 * a;
      float lut[8], *u = o;
      for (int i = 0; i < 8; i++) lut[i] = a * i;
      for (int i = 0; i < hb; i += 3)
        for (int g = 0; g < 4; g++, u += 8) {
          uint32_t w = oct(p + i, g);
          for (int j = 0; j < 8; j++, w >>= 3) u[j] += lut[w & 7];
        }
    }
    for (int i = 0; i < hs_; i++) o[i] -= shift;
  }
}

// ---------- токенизатор: BPE в стиле GPT-2 ----------

void Guppy::encodePart(const char *s, int n, int *out, int &cnt, int cap) const {
  const int start = cnt;
  for (int i = 0; i < n; i++) {
    const uint16_t id = byte_id_[(uint8_t)s[i]];
    if (id == 0xFFFF) continue;  // модель не знает такого символа
    if (cnt >= cap) { cnt = cap + 1; return; }
    out[cnt++] = id;
  }
  for (;;) {
    int best = 65536, bi = -1, bid = 0;
    for (int i = start; i + 1 < cnt; i++) {
      const uint32_t key = ((uint32_t)out[i] << 16) | out[i + 1];
      int lo = 0, hi = n_merges_;
      while (lo < hi) {
        const int m = (lo + hi) / 2;
        const uint32_t k = ((uint32_t)merges_[m * 4] << 16) | merges_[m * 4 + 1];
        if (k < key) lo = m + 1; else hi = m;
      }
      if (lo < n_merges_ && (((uint32_t)merges_[lo * 4] << 16) | merges_[lo * 4 + 1]) == key && merges_[lo * 4 + 3] < best) {
        best = merges_[lo * 4 + 3]; bi = i; bid = merges_[lo * 4 + 2];
      }
    }
    if (bi < 0) return;
    out[bi] = bid;
    memmove(out + bi + 1, out + bi + 2, (cnt - bi - 2) * sizeof(int));
    cnt--;
  }
}

static int char_kind(char c) {  // 0 пробел, 1 буква, 2 цифра, 3 знак
  if (c == ' ' || (c >= 9 && c <= 13)) return 0;
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (uint8_t)c >= 128) return 1;
  return c >= '0' && c <= '9' ? 2 : 3;
}

void Guppy::encodeText(const char *s, int *out, int &cnt, int cap) const {
  const int n = strlen(s);
  for (int i = 0; i < n && cnt <= cap;) {
    int j = i;
    if (s[i] == '\'') {  // 's 't 're 've 'm 'll 'd
      static const char *suf[] = {"s", "t", "re", "ve", "m", "ll", "d"};
      for (const char *x : suf) if (!strncmp(s + i + 1, x, strlen(x))) { j = i + 1 + strlen(x); break; }
    }
    if (j == i) {
      if (s[i] == ' ' && i + 1 < n && char_kind(s[i + 1]) != 0) j = i + 1;
      const int k = char_kind(s[j]);
      while (j < n && char_kind(s[j]) == k) j++;
      if (k == 0 && j < n && j - i > 1) j--;  // последний пробел достаётся следующему слову
    }
    encodePart(s + i, j - i, out, cnt, cap);
    i = j;
  }
}

// Только маленькие буквы и цифры, ё = е, как при обучении (norm в data.py)
static void normalize(const char *q, char *buf, int size) {
  int n = 0;
  bool gap = false;
  auto add = [&](const char *c, int k) {
    if (n + k + 1 >= size) return;
    if (gap && n) buf[n++] = ' ';
    gap = false;
    while (k--) buf[n++] = *c++;
  };
  for (const uint8_t *s = (const uint8_t *)q; *s; s++) {
    const uint8_t c = *s;
    if (c >= 'A' && c <= 'Z') { const char l = c + 32; add(&l, 1); }
    else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) add((const char *)s, 1);
    else if ((c == 0xD0 || c == 0xD1) && s[1] >= 0x80 && s[1] < 0xC0) {
      int u = (c & 31) << 6 | (*++s & 63);
      if (u >= 0x410 && u <= 0x42F) u += 32;
      if (u == 0x401 || u == 0x451) u = 0x435;
      const char l[2] = {(char)(0xC0 | u >> 6), (char)(0x80 | (u & 63))};
      if (u >= 0x430 && u <= 0x44F) add(l, 2); else gap = true;
    } else gap = true;
  }
  if (!n) buf[n++] = '?';
  buf[n] = 0;
}

// Его собственный прошлый ответ: знаки на месте, буквы маленькие, пробелы не повторяются
static void lower(const char *a, char *buf, int size) {
  int n = 0;
  for (const uint8_t *s = (const uint8_t *)a; *s && n < size - 2; s++) {
    if (*s <= ' ') { if (n && buf[n - 1] != ' ') buf[n++] = ' '; continue; }
    if (*s >= 'A' && *s <= 'Z') { buf[n++] = *s + 32; continue; }
    if ((*s == 0xD0 || *s == 0xD1) && s[1] >= 0x80 && s[1] < 0xC0) {
      int u = (s[0] & 31) << 6 | (s[1] & 63);
      s++;
      if (u >= 0x410 && u <= 0x42F) u += 32;
      if (u == 0x401) u = 0x451;
      buf[n++] = 0xC0 | u >> 6; buf[n++] = 0x80 | (u & 63);
      continue;
    }
    buf[n++] = *s;
  }
  while (n && buf[n - 1] == ' ') n--;
  buf[n] = 0;
}

int Guppy::encodeChat(const char *q, int *out, int cap) const {
  int cnt = 0;
  char buf[400];
  auto put = [&](int id) { if (cnt < cap) out[cnt++] = id; else cnt = cap + 1; };
  if (russian_) {  // [1] вопрос [2]
    normalize(q, buf, sizeof(buf));
    encodeText(buf, out, cnt, cap);
    if (cnt > cap) return -1;
    if (cnt > kMaxQuestion) { memmove(out, out + cnt - kMaxQuestion, kMaxQuestion * sizeof(int)); cnt = kMaxQuestion; }  // важнее конец
    memmove(out + 1, out, std::min(cnt, cap - 1) * sizeof(int));
    out[0] = 1; cnt++;
    put(2);
    return cnt > cap ? -1 : cnt;
  }
  put(1); encodeText("user\n", out, cnt, cap);
  // Вопрос кодируется отдельно от "user\n": перевод строки всегда закрывает группу пробелов.
  while (*q == ' ') q++;
  int n = 0;
  for (; *q && n < (int)sizeof(buf) - 1; q++) buf[n++] = (*q >= 'A' && *q <= 'Z') ? *q + 32 : *q;
  while (n && buf[n - 1] == ' ') n--;
  buf[n] = 0;
  encodeText(buf, out, cnt, cap);
  put(2); encodeText("\n", out, cnt, cap); put(1); encodeText("assistant\n", out, cnt, cap);
  return cnt > cap ? -1 : cnt;
}

// [1] вопрос [2] ответ [2] [1] вопрос [2] ... Если всё не влезает, выбрасываем самые старые пары.
// Пока разговор идёт, начало не меняем: оно уже посчитано. Иначе берём две последние пары, чтобы было куда расти.
int Guppy::encodeTalk(const History &h, const char *q, int *out, int cap) const {
  if (!russian_) return encodeChat(q, out, cap);
  const int work = cap + kRoom;  // слово сначала раскладывается по буквам: место для ответа пока свободно
  int pairs = 0;
  for (int i = 0; i < h.size; i++) pairs += !h.data[i];
  pairs /= 2;
  const char *from = h.data, *const end = h.data + h.size;
  int fallback = -1;  // с какой пары начать, если готового начала нет
  for (int first = 0; first <= pairs; first++) {
    const bool chosen = first == fallback;
    int cnt = 0, head = 0;
    bool fits = true;
    for (const char *p = from; p < end && fits;) {
      int k = encodeChat(p, out + cnt, work - cnt);
      p += strlen(p) + 1;
      if (k < 0) { fits = false; break; }
      cnt += k;
      if (!head) head = k;
      char buf[400];
      lower(p, buf, sizeof(buf));
      p += strlen(p) + 1;
      int used = 0;
      encodeText(buf, out + cnt, used, work - cnt);
      if (used > work - cnt - 1) { fits = false; break; }
      cnt += used;
      out[cnt++] = 2;
    }
    if (fits) {
      const int k = encodeChat(q, out + cnt, work - cnt);
      if (k >= 0 && cnt + k <= cap) {
        cnt += k;
        int same = 0;
        while (same < head && same < seen_n_ && seen_[same] == out[same]) same++;
        if (chosen || first == pairs || (head && same == head)) return cnt;
        if (fallback < 0) {
          fallback = std::max(first, pairs - 2);
          if (fallback == first) return cnt;
        }
      }
    }
    if (from < end) { from += strlen(from) + 1; from += strlen(from) + 1; }
  }
  return -1;
}

const char *Guppy::text(int t, int *len) const {
  if (t < 3 || t >= V) { *len = 0; return ""; }
  *len = text_off_[t + 1] - text_off_[t];
  return text_ + text_off_[t];
}

int Guppy::sample(float *p, float temperature, int top_k) {
  if (temperature <= 0) return (int)(std::max_element(p, p + V) - p);
  static const int kMaxK = 50;
  uint16_t best[kMaxK] = {};  // k лучших, по убыванию
  const int k = std::min(std::min(std::max(top_k, 1), kMaxK), V);
  int n = 0;
  for (int i = 0; i < V; i++) {
    if (n == k && !(p[i] > p[best[n - 1]])) continue;
    int j = n < k ? n++ : n - 1;
    for (; j > 0 && p[i] > p[best[j - 1]]; j--) best[j] = best[j - 1];
    best[j] = i;
  }
  const float top = p[best[0]];
  float sum = 0;
  for (int i = 0; i < k; i++) sum += p[best[i]] = expf((p[best[i]] - top) / temperature);
  rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
  float r = (rng_ >> 8) / 16777216.0f * sum;
  for (int i = 0; i < k; i++) if ((r -= p[best[i]]) < 0) return best[i];
  return best[0];
}
