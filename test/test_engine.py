"""Сверяет C++-движок с эталонным float-трансформером на случайной модели той же формы."""
import struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np

root = Path(__file__).parent.parent
sys.path.insert(0, str(root / "tools"))
from convert import build, read_checkpoint

D, H, L, NH, KV, V, S = 64, 172, 5, 8, 4, 512, 512
HS, KD = D // NH, D // NH * KV
rng = np.random.default_rng(0)


def fake():
    r = lambda *s: (rng.normal(size=s) / np.sqrt(s[-1])).astype("<f4").tobytes()
    one = lambda *s: rng.uniform(.7, 1.3, s).astype("<f4").tobytes()
    ck = struct.pack("<7i", D, H, L, NH, KV, V, S) + r(V, D) + one(L, D) + r(L, D, D) + r(L, KD, D) \
        + r(L, KD, D) + r(L, D, D) + one(L, D) + r(L, H, D) + r(L, D, H) + r(L, H, D) + one(D) + bytes(S * HS * 4)
    words = [b"<unk>", b"\n<s>\n", b"\n</s>\n"] + [b"<0x%02X>" % i for i in range(256)]
    words += [b" ", b"a", b"b", b"c", b"ab", b" ab", b"abc"]
    words += [b"zz%d" % i for i in range(V - len(words))]
    score = {b"ab": -1., b" ab": -2., b"abc": -3.}
    tk = struct.pack("<i", 8) + b"".join(struct.pack("<fi", score.get(x, -99.), len(x)) + x for x in words)
    return ck, tk, words


def reference(w, toks):
    norm = lambda x, g: g * x / np.sqrt((x * x).mean() + 1e-5)
    fr = 1 / 10000 ** (np.arange(0, HS, 2) / HS)
    ks, vs, out = [[] for _ in range(L)], [[] for _ in range(L)], []

    def rope(v, p):
        v = v.reshape(-1, HS // 2, 2)
        c, s = np.cos(p * fr), np.sin(p * fr)
        return np.stack([v[..., 0] * c - v[..., 1] * s, v[..., 0] * s + v[..., 1] * c], -1).reshape(-1, HS)

    for p, t in enumerate(toks):
        x = w["emb"][t].astype(float)
        for l in range(L):
            a = norm(x, w["rms_att"][l])
            q = rope(w["wq"][l] @ a, p)
            ks[l].append(rope(w["wk"][l] @ a, p)); vs[l].append((w["wv"][l] @ a).reshape(KV, HS))
            K, Vv = (np.repeat(np.array(z), NH // KV, axis=1) for z in (ks[l], vs[l]))
            s = np.einsum("hd,thd->ht", q, K) / np.sqrt(HS)
            s = np.exp(s - s.max(1, keepdims=True)); s /= s.sum(1, keepdims=True)
            x = x + w["wo"][l] @ np.einsum("ht,thd->hd", s, Vv).ravel()
            a = norm(x, w["rms_ffn"][l])
            h = w["w1"][l] @ a
            x = x + w["w2"][l] @ (h / (1 + np.exp(-h)) * (w["w3"][l] @ a))
        out.append(w["cls"] @ norm(x, w["rms_final"]))
    return np.array(out)


with tempfile.TemporaryDirectory() as d:
    d, (ck, tk, words) = Path(d), fake()
    blob = build(ck, tk)
    (d / "m.tlm").write_bytes(blob)
    subprocess.run(["c++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", str(root / "src/llm.cpp"), str(root / "host/main.cpp"), "-o", str(d / "llm")], check=True)
    run = lambda *a: subprocess.run([str(d / "llm"), *map(str, a)], capture_output=True, text=True, errors="replace")
    toks = [1] + [int(t) for t in rng.integers(3, V, 299)]
    cuts = (3, 20, 5000, len(blob) - 3)
    for cut in cuts:
        (d / f"bad{cut}.tlm").write_bytes(blob[:cut])
    # Проверки независимы: запускаем движок параллельно, пока Python считает эталон.
    with ThreadPoolExecutor(4) as ex:
        logits = ex.submit(run, d / "m.tlm", "--logits", *toks)
        tokens = ex.submit(run, d / "m.tlm", "abc", "--tokens")
        gen = ex.submit(run, d / "m.tlm", "ab é", "0.8", "512")
        bad = [ex.submit(run, d / f"bad{cut}.tlm", "ab") for cut in cuts]
        ref = reference(read_checkpoint(ck)[2], toks)
    r = logits.result()
    assert r.returncode == 0, r.stderr
    got = np.array([list(map(float, x.split())) for x in r.stdout.splitlines()])
    cos = (got * ref).sum(1) / np.linalg.norm(got, axis=1) / np.linalg.norm(ref, axis=1)
    print(f"300 токенов: косинус логитов средний {cos.mean():.5f}, худший {cos.min():.5f}")
    assert cos.min() > .99
    ids = list(map(int, tokens.result().stdout.split()))
    print("токены:", [words[i] for i in ids])
    assert ids == [1, words.index(b" ab"), words.index(b"c")]
    r = gen.result()
    assert r.returncode == 0, r.stderr
    print(r.stderr.strip())
    for r in (x.result() for x in bad):
        assert r.returncode == 1 and "Sanitizer" not in r.stderr, r.stderr
    print("OK, размер модели", len(blob))
