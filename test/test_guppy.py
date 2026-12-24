"""Сверяет C++-движок GuppyLM с numpy-эталоном и токенизатор с библиотекой tokenizers."""
import json, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
from tokenizers import Tokenizer
root = Path(__file__).parent.parent
sys.path.insert(0, str(root / "tools"))
from guppy import *
from convert_guppy import build

tj = root / "model/guppy/tokenizer.json"
tk, tok = Tokenizer.from_file(str(tj)), json.load(open(tj))
w = load(root / "model/guppy/pytorch_model.bin", len(tok["model"]["vocab"]))
blob, q = build(w, tok)
QS = ["hi guppy", "what's your name?", "i don't like   cats, do you?!", "it's 25 degrees", "we'll see you're ok... they've",
      "tell me a joke", "a  b", "'quoted' words 'tis", "are you hungry", "x" * 30, "hello\tthere  "]
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d / "m").write_bytes(blob)
    cuts = (3, 30, 40, 5000, 500000, len(blob) - 9)
    for c in cuts: (d / f"m{c}").write_bytes(blob[:c])
    bad = bytearray(blob); bad[36] = 7; (d / "mbad").write_bytes(bad)
    subprocess.run(["c++", "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    str(root / "src/guppy.cpp"), str(root / "host/guppy_main.cpp"), "-o", str(d / "g")], check=True)
    run = lambda m, *a: subprocess.run([str(d / "g"), str(d / m), *map(str, a)], capture_output=True, text=True, errors="replace")
    ids = [int(x) for x in np.random.default_rng(1).integers(3, len(tok["model"]["vocab"]), 40)]
    chat = tk.encode("<|im_start|>user\nare you hungry<|im_end|>\n<|im_start|>assistant\nyes. always yes. i will swim to the top right now.").ids
    with ThreadPoolExecutor(4) as ex:
        A, B = (ex.submit(run, "m", "--logits", *x) for x in (ids, chat))
        T, G = ex.submit(run, "m", "--tokens", *QS), ex.submit(run, "m", "hi guppy", "0.7", "3")
        C = ex.submit(run, "m", "--batch", *chat)
        F = [ex.submit(run, f"m{c}", "hi") for c in (*cuts, "bad")]
        refs = [forward(q, np.array([x]), 3)[0] for x in (ids, chat)]
        orig = forward(w, np.array([chat]))[0]
    for name, r, ref in (("случайные токены", A.result(), refs[0]), ("диалог", B.result(), refs[1])):
        assert r.returncode == 0, r.stderr
        got = np.array([list(map(float, l.split())) for l in r.stdout.splitlines()])
        cos = (got * ref).sum(1) / np.linalg.norm(got, axis=1) / np.linalg.norm(ref, axis=1)
        print(f"{name}: косинус с эталоном худший {cos.min():.5f}")
        assert cos.min() > .999
    print(f"диалог: тот же лучший токен, что у float-оригинала, {(got.argmax(1) == orig.argmax(1)).mean():.0%}")
    r = T.result(); assert r.returncode == 0, r.stderr
    for s, line in zip(QS, r.stdout.splitlines(), strict=True):
        want = tk.encode(f"<|im_start|>user\n{s.strip(' ')}<|im_end|>\n<|im_start|>assistant\n").ids
        assert list(map(int, line.split())) == want, (s, line, want)
    r = C.result(); assert r.returncode == 0 and "same" in r.stdout, r.stdout + r.stderr
    print("чтение пачкой и с готовым началом: совпало бит в бит")
    r = G.result(); assert r.returncode == 0, r.stderr
    print("ответ:", r.stdout.strip(), "|", r.stderr.strip())
    for x in F:
        r = x.result(); assert r.returncode == 1 and "Sanitizer" not in r.stderr, r.stderr
print("OK, модель", len(blob), "байт")
