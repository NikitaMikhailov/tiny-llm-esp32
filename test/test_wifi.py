"""Проверка по настоящему Wi-Fi: python3 test/test_wifi.py [http://domovoy.local]"""
import json, sys, time, urllib.error, urllib.request as u
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
B = sys.argv[1] if len(sys.argv) > 1 else "http://domovoy.local"


def call(path, body=None, t=60):
    t0 = time.time()
    try: r = u.urlopen(u.Request(B + path, None if body is None else json.dumps(body).encode()), timeout=t); code, d = r.status, r.read()
    except urllib.error.HTTPError as e: code, d = e.code, e.read()
    return code, d, time.time() - t0


def ask(q, **k): return call("/v1/chat/completions", {"messages": [{"role": "user", "content": q}], **k})


c, d, t = call("/"); import gzip
assert gzip.decompress(d) == (Path(__file__).parent.parent / "web/index.html").read_bytes(); print(f"страница совпала, {t:.2f} с")
ts = [call("/api/status")[2] for _ in range(20)]; print(f"статус x20: в среднем {sum(ts)/20:.2f} с, худший {max(ts):.2f} с")
assert call("/api/wifi", {"ssid": "x", "password": "12345678"})[0] == 403 and call("/api/networks")[0] == 403; print("настройка Wi-Fi из домашней сети закрыта")
c, d, t = ask("ты голодный?", temperature=0); r = json.loads(d); print(r["choices"][0]["message"]["content"], r["usage"], r["timings"], f"{t:.1f} с")
long = {"messages": [{"role": "system", "content": "s" * 20000}, {"role": "user", "content": "расскажи сказку"}], "stream": True}
c, d, t = call("/v1/chat/completions", long); assert c == 200 and b"[DONE]" in d; print("длинная история и поток: ок")
talk = []
for q in ("Привет, меня зовут Никита", "Где мои тапки?", "Почему ты их прячешь?", "А как меня зовут?", "Загадай загадку", "Не знаю, сдаюсь"):
    talk.append({"role": "user", "content": q}); c, d, t = call("/v1/chat/completions", {"messages": talk, "temperature": 0}); r = json.loads(d); assert c == 200, d
    talk.append(r["choices"][0]["message"]); print(f"  {q} -> {talk[-1]['content']}  [{r['usage']['prompt_tokens']} ток. прочитано за {r['timings']['prompt_ms']} мс]")
assert "Никита" in talk[7]["content"]
with ThreadPoolExecutor(8) as ex:
    f = [ex.submit(ask, "привет") for _ in range(4)]; time.sleep(.5)
    g = [ex.submit(call, "/api/status") for _ in range(3)]
    print("4 вопроса сразу:", sorted(x.result()[0] for x in f), "статус во время ответа, с:", [round(x.result()[2], 2) for x in g])
print(json.loads(call("/api/status")[1]))
