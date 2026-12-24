// c++ -std=c++17 -g -fsanitize=address,undefined -Wall -o /tmp/t test/test_net.cpp && /tmp/t
#include <assert.h>
#include <stdlib.h>
#include <string>
#include "../src/dns.h"
#include "../src/json.h"

static ChatRequest *parse(const std::string &s, size_t step = 1) {
  auto *r = new ChatRequest;
  for (size_t i = 0; i < s.size(); i += step) r->feed(s.data() + i, std::min(step, s.size() - i));
  return r;
}
#define IS(r, want) do { auto *x = r; assert(x->ok()); if (strcmp(x->question, want)) { printf("[%s]\n", x->question); abort(); } delete x; } while (0)
#define BAD(s) do { auto *x = parse(s); if (x->ok()) { puts(s); abort(); } delete x; } while (0)

int main() {
  const std::string full = R"({"model":"guppy","messages":[{"role":"system","content":"be nice"},{"content":"hi \"g\"\n","role":"user"},
    {"role":"assistant","content":"x"}],"stream":true,"temperature":0.5,"tools":[],"o":{},"n":null})";
  for (size_t st : {1, 7, 1000}) {
    auto *r = parse(full, st);
    assert(r->ok() && r->stream && r->temperature == 0.5f && !strcmp(r->question, "hi \"g\"\n"));
    delete r;
  }
  IS(parse(R"({"messages":[{"role":"user","content":"one"},{"role":"user","content":[{"type":"text","text":"tw"},{"type":"image_url","image_url":{"url":"z"}},{"type":"text","text":"o"}]}]})"), "two");
  IS(parse(R"({"messages":[{"role":"user","content":"\u043f\ud83d\ude00\u0000!"}]})"), "п😀!");
  {  // прошлые реплики: полные пары остаются, вопрос без ответа и слишком длинные выпадают
    auto *t = parse(R"({"messages":[{"role":"system","content":"s"},{"role":"user","content":"a"},{"role":"assistant","content":"b"},{"role":"user","content":"lost"},{"content":"c","role":"user"},{"role":"assistant","content":"d"},{"role":"user","content":"e"}]})");
    assert(t->ok() && !strcmp(t->question, "e") && t->history.size == 8 && !memcmp(t->history.data, "a\0b\0c\0d\0", 8)); delete t;
    std::string m = "{\"messages\":[", big(390, 'x');
    for (int i = 0; i < 9; i++) m += "{\"role\":\"user\",\"content\":\"q" + std::to_string(i) + "\"},{\"role\":\"assistant\",\"content\":\"" + big + "\"},";
    t = parse(m + "{\"role\":\"user\",\"content\":\"z\"}]}");
    assert(t->ok() && !strcmp(t->question, "z") && t->history.size == 2 * (3 + 391) && !strncmp(t->history.data, "q7", 3)); delete t;
    History h; const std::string huge(600, 'y');
    h.add("a", "b"); h.add(huge.c_str(), huge.c_str()); assert(!h.size);
  }
  IS(parse(R"({"x":{"messages":[{"role":"user","content":"no"}]},"messages":[]})"), "");
  IS(parse(R"({"a.messages[]":1,"messages":[{"role":"user","content":null}]})"), "");
  auto *l = parse("{\"messages\":[{\"role\":\"user\",\"content\":\"" + std::string(5000, 'a') + "\"}]}");
  assert(l->ok() && l->too_long); delete l;
  for (const char *s : {"", "{", "{]", "[}", "{\"a\"}", "{\"a\":1,}", "{} x", "{\"a\":\"\\q\"}", "{\"a\":\"\\u12g4\"}", "{,}", "[1 2]", "abc"}) BAD(s);
  BAD(std::string(500, '[').c_str());
  WifiRequest w; const char *wj = R"({"ssid":"My \"net\"","password":"p\\w"})"; w.feed(wj, strlen(wj));
  assert(w.ok() && w.valid && !strcmp(w.ssid, "My \"net\"") && !strcmp(w.password, "p\\w"));
  WifiRequest w2; const std::string big = "{\"ssid\":\"" + std::string(40, 'x') + "\"}"; w2.feed(big.data(), big.size()); assert(!w2.valid);
  char e[40]; json_escape(e, sizeof e, "a\"\\\n", 4); assert(!strcmp(e, "a\\\"\\\\\\u000a"));
  assert(json_escape(e, sizeof e, std::string(100, '\n').c_str(), 100) < 40);

  const uint8_t ip[4] = {10, 0, 0, 7};
  auto q = [](const char *name, int n, int type) { std::string s("\0\1\0\0\0\1\0\0\0\0\0\0", 12); s.append(name, n); s += '\0'; s += (char)type; s += std::string("\0\1", 2); return s; };
#define U(s) (const uint8_t *)(s).data(), (int)(s).size()
  const std::string me = q("\5Guppy\5local", 13, 1), other = q("\5guppx\5local", 13, 1), sub = q("\1a\5guppy\5local", 15, 1), ptr = q("\5guppy\5local", 13, 12);
  assert(mdns_asks_me(U(me)) == 1 && mdns_asks_me(U(q("\5guppy\5local", 13, 28))) == 1 && mdns_asks_me(U(q("\7Domovoy\5local", 15, 1))) == 0);
  assert(mdns_asks_me(U(other)) < 0 && mdns_asks_me(U(sub)) < 0 && mdns_asks_me(U(ptr)) < 0 && mdns_asks_me(U(q("\7domovoj\5local", 15, 1))) < 0);
  uint8_t out[300];
  assert(mdns_answer(out, ip, 1) == 56 && mdns_answer(out, ip, 0) == 58);
  {  // простой клиент: ответ повторяет номер и вопрос, адрес только на вопрос об IPv4
    std::string v = q("\7domovoy\5local", 15, 1); v[0] = 0x12; v[1] = 0x34;
    const int k = dns_captive(U(v), out, ip);
    assert(k == (int)v.size() + 16 && out[0] == 0x12 && out[1] == 0x34 && (out[2] & 0x80) && out[7] == 1 && !memcmp(out + 12, v.data() + 12, v.size() - 12) && !memcmp(out + k - 4, ip, 4));
    v = q("\7domovoy\5local", 15, 28); assert(dns_captive(U(v), out, ip) == (int)v.size() && out[7] == 0);
  }
  const int n = dns_captive(U(me), out, ip);
  assert(n == (int)me.size() + 16 && out[7] == 1 && !memcmp(out + n - 4, ip, 4));
  assert(dns_captive(U(q("\5guppy\5local", 13, 28)), out, ip) == (int)me.size() && !out[7]);
  srand(1);  // случайная порча: не должно быть выхода за границы
  for (int i = 0; i < 200000; i++) {
    std::string s = i & 1 ? me : full;
    for (int k = rand() % 6; k >= 0; k--) s[rand() % s.size()] = rand();
    s.resize(rand() % (s.size() + 1));
    uint8_t *h = (uint8_t *)malloc(s.size()); memcpy(h, s.data(), s.size());
    if (i & 1) { mdns_asks_me(h, s.size()); dns_captive(h, s.size(), out, ip); }
    else { ChatRequest r; r.feed((char *)h, s.size()); r.ok(); }
    free(h);
  }
  puts("OK");
}
