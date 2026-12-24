// Тот же движок на Mac: ./llm model.tlm [prompt] [temp] [n] [seed]
//   ./llm model.tlm --logits 1 5 7 ...   печатает логиты после каждого токена (для теста)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <vector>

#include "../src/llm.h"

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  FILE *f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 1; }
  fseek(f, 0, SEEK_END);
  const size_t size = ftell(f);
  rewind(f);
  std::vector<uint32_t> blob(size / 4 + 1);
  if (fread(blob.data(), 1, size, f) != size) return 1;
  fclose(f);
  Llm m;
  if (!m.begin((uint8_t *)blob.data(), size, 512)) { fprintf(stderr, "%s\n", m.error()); return 1; }
  if (argc > 2 && !strcmp(argv[2], "--logits")) {
    for (int i = 3; i < argc; i++) {
      float *l = m.forward(atoi(argv[i]), i - 3);
      for (int j = 0; j < m.config().vocab; j++) printf("%.6g ", l[j]);
      puts("");
    }
    return 0;
  }
  std::vector<int> t(m.context());
  const int n = m.encode(argc > 2 ? argv[2] : "", t.data(), (int)t.size());
  if (n < 0) return 1;
  if (argc > 3 && !strcmp(argv[3], "--tokens")) {
    for (int i = 0; i < n; i++) printf("%d ", t[i]);
    puts("");
    return 0;
  }
  const float temp = argc > 3 ? atof(argv[3]) : 0.8f;
  const int steps = argc > 4 ? atoi(argv[4]) : 256;
  m.seed(argc > 5 ? atoi(argv[5]) : 42);
  int tok = t[0], pos = 0;
  char buf[256];
  auto t0 = std::chrono::steady_clock::now();
  for (; pos < steps && pos < m.context(); pos++) {
    float *l = m.forward(tok, pos);
    const int next = pos + 1 < n ? t[pos + 1] : m.sample(l, temp, 0.9f);
    if (next == 1 || next == 2) break;
    fwrite(buf, 1, m.decode(tok, next, buf, sizeof buf), stdout);
    tok = next;
  }
  const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  fprintf(stderr, "\n[%d tok, %.0f tok/s, RAM %zu bytes]\n", pos, pos / s, m.ramUsed());
}
