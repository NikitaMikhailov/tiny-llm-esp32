// Два крошечных ответчика: domovoy.local и прежний guppy.local (mDNS) в домашней сети и «любое имя - это я» в сети самой платы.
// Готовая библиотека mDNS занимает 35 КБ flash, которых нет. ip - 4 байта в порядке записи.
#pragma once
#include <stdint.h>
#include <string.h>

static inline int dns_a(uint8_t *o, uint32_t ttl, bool flush, const uint8_t *ip) {
  const uint8_t r[] = {0, 1, (uint8_t)(flush ? 0x80 : 0), 1, 0, 0, (uint8_t)(ttl >> 8), (uint8_t)ttl, 0, 4, ip[0], ip[1], ip[2], ip[3]};
  memcpy(o, r, 14);
  return 14;
}

static const char *const kMdnsNames[] = {"\7domovoy\5local", "\5guppy\5local"};
static const int kMdnsLens[] = {15, 13};  // вместе с завершающим нулём

// Ответ mDNS: адрес и запись NSEC «других адресов (IPv6) нет», иначе Mac ждёт их несколько секунд.
static inline int mdns_answer(uint8_t *o, const uint8_t *ip, int name) {
  const uint8_t h[12] = {0, 0, 0x84, 0, 0, 0, 0, 2, 0, 0, 0, 0};
  memcpy(o, h, 12);
  int n = 12 + kMdnsLens[name];
  memcpy(o + 12, kMdnsNames[name], kMdnsLens[name]);
  n += dns_a(o + n, 120, true, ip);
  const uint8_t nsec[] = {0xC0, 12, 0, 47, 0x80, 1, 0, 0, 0, 120, 0, 5, 0xC0, 12, 0, 1, 0x40};
  memcpy(o + n, nsec, sizeof(nsec));
  return n + sizeof(nsec);
}

// Какое из наших имён спрашивают, -1 = никакое. Сжатые имена в вопросах пропускаются как чужие.
static inline int mdns_asks_me(const uint8_t *q, int len) {
  if (len < 12 || (q[2] & 0x80)) return -1;
  int p = 12;
  for (int left = q[4] << 8 | q[5]; left > 0; left--) {
    bool mine[2] = {true, true};
    int k = 0;
    for (;;) {
      if (p >= len) return -1;
      const int l = q[p];
      if (l > 63) { if (p + 2 > len) return -1; p += 2; mine[0] = mine[1] = false; break; }
      if (p + 1 + l > len) return -1;
      for (int i = 0; i <= l; i++, k++) {
        uint8_t c = q[p + i];
        if (i && c >= 'A' && c <= 'Z') c += 32;
        for (int m = 0; m < 2; m++) if (k >= kMdnsLens[m] || c != (uint8_t)kMdnsNames[m][k]) mine[m] = false;
      }
      p += l + 1;
      if (!l) break;
    }
    if (p + 4 > len) return -1;
    const int type = q[p] << 8 | q[p + 1];
    p += 4;
    for (int m = 0; m < 2; m++) if (mine[m] && k == kMdnsLens[m] && (type == 1 || type == 28 || type == 255)) return m;
  }
  return -1;
}

// Обычный DNS для сети платы: телефон сам откроет страницу настройки. out не меньше 300 байт.
static inline int dns_captive(const uint8_t *q, int len, uint8_t *out, const uint8_t *ip) {
  if (len < 17 || (q[2] & 0xF8) || q[4] || q[5] != 1) return 0;
  int p = 12;
  while (p < len && q[p]) { if (q[p] > 63) return 0; p += q[p] + 1; }
  if (p + 5 > len || p > 266) return 0;
  const bool a = q[p + 1] == 0 && q[p + 2] == 1;
  p += 5;
  memcpy(out, q, p);
  out[2] = 0x84 | (q[2] & 1); out[3] = 0;
  out[6] = 0; out[7] = a; memset(out + 8, 0, 4);
  if (!a) return p;
  out[p++] = 0xC0; out[p++] = 12;
  return p + dns_a(out + p, 30, false, ip);
}
