// Прошлые реплики: пары "вопрос, ответ" подряд, каждая строка с нулём на конце. Старые вытесняются.
#pragma once
#include <string.h>

struct History {
  static const int kCap = 1000;
  char data[kCap];
  int size = 0;

  void clear() { size = 0; }
  void add(const char *q, const char *a) {
    const int ql = strlen(q) + 1, al = strlen(a) + 1;
    if (ql + al > kCap) { clear(); return; }  // без этой пары старые сбивали бы с толку
    while (size + ql + al > kCap) drop();
    memcpy(data + size, q, ql);
    memcpy(data + size + ql, a, al);
    size += ql + al;
  }
  void drop() {
    int n = strlen(data) + 1;
    n += strlen(data + n) + 1;
    memmove(data, data + n, size - n);
    size -= n;
  }
};
