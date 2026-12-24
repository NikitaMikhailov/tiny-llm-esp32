"""Страница и API на Mac без платы: python3 tools/web_mock.py [порт] [--setup]. Отвечает та же модель, собранная для Mac."""
import json, subprocess, sys, tempfile, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
root = Path(__file__).parent.parent
exe = Path(tempfile.gettempdir()) / "guppy_mock"
subprocess.run(["c++", "-O2", "-std=c++17", root / "src/guppy.cpp", root / "host/guppy_main.cpp", "-o", exe], check=True)
setup, t0, wifi = "--setup" in sys.argv, time.time(), {"wifi": "none", "reason": "", "ssid": ""}


class H(BaseHTTPRequestHandler):
    def out(self, code, body, kind="application/json"):
        b = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code); self.send_header("Content-Type", kind); self.send_header("Content-Length", len(b)); self.end_headers(); self.wfile.write(b)

    def do_GET(self):
        if self.path == "/": return self.out(200, (root / "web/index.html").read_bytes(), "text/html; charset=utf-8")
        if self.path == "/api/networks":
            time.sleep(1); return self.out(200, [{"ssid": "Dom", "rssi": -48, "open": False}, {"ssid": "Sosedi 2.4", "rssi": -79, "open": False}])
        if self.path == "/api/status":
            on = {"wifi": "online", "ssid": "Dom", "reason": ""} if not setup else wifi
            return self.out(200, {"setup": setup, "ip": "192.168.1.42", "rssi": -48, "heap": 50000, "context": 112, "model_bytes": 1241188, "tok_s": 13.3, "uptime": int(time.time() - t0), "waiting": 0, **on})
        self.out(404, {"error": {"message": "no such page"}})

    def do_POST(self):
        r = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path == "/api/wifi":
            good = r["password"] == "correct-one"
            wifi.update(wifi="online" if good else "failed", reason="" if good else "password", ssid=r["ssid"]); return self.out(200, {})
        q = r["messages"][-1]["content"]
        if len(q) > 150: return self.out(400, {"error": {"message": "question is too long"}})
        talk = [m["content"] for m in r["messages"]]
        a = subprocess.run([exe, root / "model/domovoy.bin", "--reply", str(r.get("temperature", .7)), str(int(time.time())), *talk], capture_output=True, text=True).stdout.strip()
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        time.sleep(2)
        for i, w in enumerate(a.split(" ")):
            self.wfile.write(b"data: " + json.dumps({"choices": [{"delta": {"content": " " * (i > 0) + w}}]}).encode() + b"\n\n"); time.sleep(.3)
        self.wfile.write(b'data: {"choices":[{"delta":{}}],"timings":{"predicted_per_second":13.3}}\n\ndata: [DONE]\n\n')

    def log_message(self, *a): pass


port = next((int(a) for a in sys.argv[1:] if a.isdigit()), 8123)
print(f"http://localhost:{port}", flush=True)
ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
