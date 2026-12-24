// ./guppy model.bin "вопрос" [temp] [seed] | --logits id id ... | --tokens "вопрос"... | --talk temp "вопрос" "вопрос"... | --history "вопрос" "ответ"... "вопрос" | --reply temp seed "вопрос" "ответ"... "вопрос"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "../src/guppy.h"
#include "../src/speech.h"

int main(int argc, char **argv) {
  if (argc < 3) return 2;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return 1;
  fseek(f, 0, SEEK_END);
  const size_t size = ftell(f);
  rewind(f);
  std::vector<uint32_t> b(size / 4 + 1);
  if (fread(b.data(), 1, size, f) != size) return 1;
  fclose(f);
  Guppy g;
  if (!g.begin((uint8_t *)b.data(), size, 128)) { fprintf(stderr, "%s\n", g.error()); return 1; }
  int t[128];
  if (!strcmp(argv[2], "--logits")) {
    for (int i = 3; i < argc; i++) {
      const int id = atoi(argv[i]);
      const float *l = g.forward(&id, 1, i - 3);
      for (int j = 0; j < g.vocab(); j++) printf("%.6g ", l[j]);
      puts("");
    }
  } else if (!strcmp(argv[2], "--batch")) {  // чтение пачкой и с готовым началом = чтение по одному, бит в бит
    int n = 0;
    for (int i = 3; i < argc; i++) t[n++] = atoi(argv[i]);
    std::vector<float> one, p;
    for (int len = 1; len <= n; len++) {
      const float *l = g.forward(&t[len - 1], 1, len - 1);
      one.assign(l, l + g.vocab());
      Guppy f;
      if (!f.begin((uint8_t *)b.data(), size, 128)) return 1;
      l = f.prompt(t, len);
      if (memcmp(l, one.data(), one.size() * 4)) { printf("batch differs at %d\n", len); return 1; }
      if (len > 4) {  // другой конец после общего начала, затем снова прежний
        std::vector<int> u(t, t + len);
        u[len - 2] ^= 1; f.prompt(u.data(), len); f.prompt(t, 2);
        l = f.prompt(t, len);
        if (memcmp(l, one.data(), one.size() * 4)) { printf("cache differs at %d\n", len); return 1; }
      }
    }
    puts("same");
  } else if (!strcmp(argv[2], "--tokens")) {
    for (int a = 3; a < argc; a++) {
      const int n = g.encodeChat(argv[a], t, 92);
      if (n < 0) printf("-1");
      for (int i = 0; i < n; i++) printf("%d ", t[i]);
      puts("");
    }
  } else if (!strcmp(argv[2], "--history")) {
    History h;
    for (int a = 3; a + 2 < argc; a += 2) h.add(argv[a], argv[a + 1]);
    const int n = g.encodeTalk(h, argv[argc - 1], t, g.context() - Guppy::kRoom);
    for (int i = 0; i < n; i++) printf("%d ", t[i]);
    puts("");
  } else if (!strcmp(argv[2], "--talk") || !strcmp(argv[2], "--reply")) {  // разговор целиком, как по USB, или один ответ на историю
    const bool reply = argv[2][2] == 'r';
    History h;
    int a = 4;
    if (reply) {
      g.seed(atoi(argv[4]));
      for (a = 5; a + 2 < argc; a += 2) h.add(argv[a], argv[a + 1]);
    }
    for (; a < argc; a++) {
      const int n = g.encodeTalk(h, argv[a], t, g.context() - Guppy::kRoom);
      if (n < 0) return 1;
      float *l = g.prompt(t, n);
      Speech sp;
      std::string said;
      for (int pos = n;; pos++) {
        const int tok = g.sample(l, atof(argv[3]), 50);
        if (tok < 3) break;
        int len;
        const char *s = g.text(tok, &len);
        if (said.empty() && len && *s == ' ') { s++; len--; }
        sp.feed(s, len, [&](const char *p, int k) { said.append(p, k); return true; });
        if (pos >= g.context()) break;
        l = g.forward(&tok, 1, pos);
      }
      puts(said.c_str());
      h.add(argv[a], said.c_str());
    }
  } else {
    const float temp = argc > 3 ? atof(argv[3]) : 0.7f;
    g.seed(argc > 4 ? atoi(argv[4]) : 1);
    const int n = g.encodeChat(argv[2], t, g.context());
    float *l = n > 0 ? g.prompt(t, n) : nullptr;
    for (int pos = n; l; pos++) {
      const int tok = g.sample(l, temp, 50);
      if (tok < 3) break;
      int len;
      const char *s = g.text(tok, &len);
      fwrite(s, 1, len, stdout);
      if (pos >= g.context()) break;
      l = g.forward(&tok, 1, pos);
    }
    printf("\n");
    fprintf(stderr, "RAM %zu\n", g.ramUsed());
  }
}
