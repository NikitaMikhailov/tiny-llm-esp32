"""Сервер на самой плате, без Wi-Fi: tools/flash_domovoy.sh app domovoy_test, затем
uv run --with pyserial python test/test_board.py. После проверки верните обычную: tools/flash_domovoy.sh app"""
import codecs, functools, glob, json, re, sys, time
from pathlib import Path
import serial
sys.path.insert(0, str(Path(__file__).parent.parent / "tools"))
from chat import Frames
print = functools.partial(print, flush=True)
s = serial.Serial(); s.port, s.baudrate, s.timeout, s.exclusive = glob.glob("/dev/cu.usbserial*")[0], 115200, .05, True
s.dtr = s.rts = False; s.open()
fr, buf, dec = Frames(), "", codecs.getincrementaldecoder("utf-8")("replace")  # буква может попасть в два кадра


def pump(sec, until=None, n=1):
    global buf
    end = time.time() + sec
    while time.time() < end and not (until and buf.count(until) >= n):
        for t in fr.feed(s.read(min(s.in_waiting, 4096) or 1)): buf += dec.decode(t).replace("\x04", "")
    assert not until or buf.count(until) >= n, f"нет ответа: {buf[-600:]}"


def http(*reqs, sec=60, gap=.3):
    global buf
    buf = ""
    for r in reqs: s.write(f"/http {r}\n".encode()); pump(gap)
    pump(sec, "min heap", len(reqs)); pump(.1)
    out, buf = buf, ""
    return out


def ask(q, **k): return "POST /v1/chat/completions " + json.dumps({"messages": [{"role": "user", "content": q}], "temperature": 0, **k}, separators=(",", ":"))


for _ in range(20):
    s.write(b"\x10"); pump(.5)
    if fr.next is not None: break
pump(1)
r = http("GET /"); assert "200 OK" in r and "gzip" in r; print("страница:", r.split("<")[-1])
r = http("GET /api/status"); st = json.loads(re.search(r'\{"setup.*?\}', r)[0]); home = st["wifi"] == "online"; assert st["setup"] is not home; print(st)
r = http("GET /v1/models"); assert '"id":"domovoy"' in r
r = http("GET /nope"); assert "404 Not Found" in r if home else "302 Found" in r and "Location: http://192.168.4.1/" in r
r = http("GET /api/networks")
if home: assert "403" in r; print("из домашней сети настройка Wi-Fi закрыта")
else: nets = json.loads(re.search(r"\[.*\]", re.sub(r"\r\n[0-9a-f]+\r\n", "", r), re.S)[0]); print("сетей видно:", len(nets), r.split("<")[-1])
for body in ("POST /v1/chat/completions {oops", "POST /v1/chat/completions {}", *([] if home else ['POST /api/wifi {"ssid":"x","password":"123"}']), ask("слово " * 60)):
    r = http(body); assert "400 Bad Request" in r, r
r = http(ask("расскажи сказку", stream=True))
text = "".join(json.loads(x)["choices"][0]["delta"].get("content", "") for x in re.findall(r"data: (\{.*\})", r))
assert "[DONE]" in r and text; print("поток:", text, r.split("<")[-1])
r = http(ask("расскажи сказку")); full = re.search(r'"content":"(.*?)"\}', re.sub(r"\r\n[0-9a-f]+\r\n", "", r))[1]
print("целиком:", full); assert full == text
talk = [{"role": "user", "content": "меня зовут Никита"}, {"role": "assistant", "content": "Никита, значит. Запомню. Ненадолго."}]
r = http("POST /v1/chat/completions " + json.dumps({"messages": talk + [{"role": "user", "content": "как меня зовут"}], "temperature": 0}, ensure_ascii=False, separators=(",", ":")))
print("память:", re.search(r'"content":"(.*?)"\}', re.sub(r"\r\n[0-9a-f]+\r\n", "", r))[1]); assert "Никита" in r
print("обрыв:", http("!" + ask("привет", stream=True)).strip())
pump(5)  # плата замечает обрыв, только дочитав вопрос
r = http(*["~" + ask("привет", stream=True)] * 4, sec=70)  # один отвечает, двое ждут, четвёртому отказ
print(r.strip())
assert r.count("503") == 1 and r.count("DONE") == 3, r
print("OK, кадров потеряно", fr.lost)
