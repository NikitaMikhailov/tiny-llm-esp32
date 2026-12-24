"""Сверяет движок с моделью в PyTorch для 3 и 4 уровней, разбор вопроса и речь.
python test/test_domovoy.py [runs/x/model.pt] - без файла берёт случайные веса."""
import json, random, subprocess, sys, tempfile
from pathlib import Path
import numpy as np, torch
root = Path(__file__).parent.parent
sys.path.insert(0, str(root / "domovoy"))
from convert import build
from data import World, norm
from train import Net, tokenizer
tk = tokenizer(None, root / "domovoy/tokenizer.json"); tok = json.loads((root / "domovoy/tokenizer.json").read_text())
nets, linear = [], torch.nn.functional.linear


def rounded(x, w, b=None):
    """Так же вход слоёв округляет движок: 1/20000 от наибольшего значения строки."""
    z = x.abs().amax(-1, keepdim=True) / 20000 + 1e-30
    return linear((x / z).round() * z, w, b)


def close(a, b): return ((a * b).sum(1) / np.linalg.norm(a, axis=1) / np.linalg.norm(b, axis=1)).min()


if len(sys.argv) > 1:
    c = torch.load(sys.argv[1], map_location="cpu", weights_only=True); n = Net(**c["cfg"]); n.load_state_dict(c["sd"]); nets.append(n)
else:
    torch.manual_seed(0); nets = [Net(tk.get_vocab_size(), L=2, levels=l) for l in (3, 4)]
w, r = World(), random.Random(3)
QS = ["Привет, как ты там?", "ЁЖИК   и ёлка!!!", "...", "", "Ты ChatGPT-5?", "сколько будет 7*8", "«Кавычки» — тире…", "😀 смайлик 😀", "  а  ", "раз " * 90] + [w.sample(r)[0] for _ in range(60)]
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d / "s.cpp").write_text(f'#include <stdio.h>\n#include <string.h>\n#include "{root}/src/speech.h"\nint main(int n,char**v){{Speech s;for(int i=1;i<n;i++)s.feed(v[i],strlen(v[i]),[](const char*p,int k){{fwrite(p,1,k,stdout);return true;}});}}')
    cc = ["c++", "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([*cc, str(root / "src/guppy.cpp"), str(root / "host/guppy_main.cpp"), "-o", str(d / "g")], check=True)
    subprocess.run([*cc, str(d / "s.cpp"), "-o", str(d / "s")], check=True)
    parts = "не я это. ёлка? мыши, 5 штук! вот".encode()
    for k in (1, 2, 3, 50):
        got = subprocess.run([str(d / "s").encode(), *(parts[i:i + k] for i in range(0, len(parts), k))], capture_output=True, check=True).stdout.decode()
        assert got == "Не я это. Ёлка? Мыши, 5 штук! Вот", got
    for net in nets:
        net.eval()
        with torch.no_grad():  # позиции на плате лежат в 8 битах
            pe = net.pos_emb.weight; z = pe.abs().amax(1, keepdim=True) / 127; pe.copy_((pe / z).round() * z)
        blob = build(net.cfg, net.state_dict(), tok); (d / "m").write_bytes(blob)
        run = lambda *a: subprocess.run([str(d / "g"), str(d / "m"), *map(str, a)], capture_output=True, text=True, errors="replace")
        worst, own, same = [], [], []
        for _ in range(60):
            ids = [z for q, a, *_ in w.talk.sample(r) for z in (1, *tk.encode(q).ids[-48:], 2, *tk.encode(a).ids, 2)][:net.cfg["S"]]
            x = run("--logits", *ids); assert x.returncode == 0, x.stderr
            got = np.array([list(map(float, l.split())) for l in x.stdout.splitlines()])
            with torch.no_grad():
                ref = net(torch.tensor([ids]))[0].numpy()
                torch.nn.functional.linear = rounded; own.append(close(net(torch.tensor([ids]))[0].numpy(), ref)); torch.nn.functional.linear = linear
            worst.append(close(got, ref)); same.append((got.argmax(1) == ref.argmax(1)).mean())
        err, base = 1 - np.median(worst), 1 - np.median(own)
        print(f"уровней {net.levels}: косинус худший {min(worst):.5f}, обычный {np.median(worst):.5f}; PyTorch с тем же округлением {min(own):.5f}, {np.median(own):.5f}; тот же лучший токен {np.mean(same):.1%}, файл {len(blob)}")
        # Сжатая до 3 бит память усиливает округление, поэтому мерка - не число, а сам PyTorch с таким же округлением
        assert err < 2 * base + 1e-5 and min(worst) > .99 and np.mean(same) > .98
        x = run("--batch", *ids); assert x.returncode == 0 and "same" in x.stdout, x.stdout + x.stderr
        x = run("--tokens", *QS); assert x.returncode == 0, x.stderr
        for s, l in zip(QS, x.stdout.splitlines(), strict=True):
            assert list(map(int, l.split())) == [1, *tk.encode(norm(s)).ids[-48:], 2], (s, l)
        def want(talk, q):  # без готового начала плата берёт две последние пары, а если не влезли - меньше
            one = lambda x: [1, *tk.encode(norm(x)).ids[-48:], 2]
            h = [[*one(a), *tk.encode(" ".join(b.lower().split())).ids, 2] for a, b in talk][-2:]
            while h and sum(map(len, h)) + len(one(q)) > net.cfg["S"] - 36: h = h[1:]
            return [t for z in h for t in z] + one(q)
        for i in range(60):
            t = [x[:2] for x in w.talk.sample(r, turns=1 + i % 6)] + ([("слово " * 30, "Ёж,  да ЁЛКА! " * 4)] if i % 7 == 0 else [])
            x = run("--history", *[z for p in t for z in p], "А что?"); assert x.returncode == 0, x.stderr
            assert list(map(int, x.stdout.split())) == want(t, "А что?"), t
        x = run("--talk", 0, *["Привет!", "Как дела?", "А ещё?"] * 4); assert x.returncode == 0 and x.stdout.count("\n") == 12, x.stderr
        for cut in (3, 40, 5000, len(blob) - 9):
            (d / "c").write_bytes(blob[:cut]); x = subprocess.run([str(d / "g"), str(d / "c"), "а"], capture_output=True, text=True); assert x.returncode == 1 and "Sanitizer" not in x.stderr
print("OK")
