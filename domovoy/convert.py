"""Обученный домовой -> файл для платы. python domovoy/convert.py runs/x/model.pt model/domovoy.bin"""
import json, struct, sys
from pathlib import Path
import numpy as np, torch
sys.path.insert(0, str(Path(__file__).parent.parent / "tools"))
from convert_guppy import byte_alphabet, pad, pack as pack_guppy, LIMIT
from train import STEP, HERE


def pack(c, levels):
    if levels == 8: return pack_guppy(c, 8)
    per = {4: 4, 3: 5}[levels]
    g = c.reshape(c.shape[0], -1, 4, per).astype(np.uint16)
    g = (g * levels ** np.arange(per)).sum(-1).astype(np.uint8)
    return g.transpose(1, 0, 2).tobytes()


def build(cfg, sd, tok):
    w = {k: v.float().cpu().numpy() for k, v in sd.items()}
    f = lambda a: a.astype("<f4").tobytes()

    def mat(name, levels):
        m = w[name]
        s = np.sqrt((m * m).mean(1, keepdims=True)) * STEP[levels] + 1e-9
        z = m / s
        if levels == 3: c, book = np.rint(z).clip(-1, 1) + 1, [-1, 0, 1]
        else: c, book = (np.floor(z / 2).clip(-levels // 2, levels // 2 - 1) + levels // 2), range(1 - levels, levels, 2)
        return struct.pack("<i", levels) + np.array(book, np.int8).tobytes().ljust(16, b"\0") + f(s) + pack(c.astype(np.uint8), levels)

    pe = w["pos_emb.weight"]
    s = np.abs(pe).max(1) / 127 + 1e-12
    out = [mat("tok_emb.weight", cfg["emb_levels"]), f(s), np.rint(pe / s[:, None]).astype(np.int8).tobytes()]
    for i in range(cfg["L"]):
        p = f"blocks.{i}."
        for m, n in (("qkv", "norm1"), ("out", None), ("up", "norm2"), ("down", None)):
            if n: out += [f(w[p + n + ".weight"]), f(w[p + n + ".bias"])]
            out += [mat(p + m + ".weight", cfg["levels"]), f(w[p + m + ".bias"])]
    out += [f(w["norm.weight"]), f(w["norm.bias"])]
    vocab, merges = tok["model"]["vocab"], [tuple(m.split(" ")) if isinstance(m, str) else tuple(m) for m in tok["model"]["merges"]]
    alpha = byte_alphabet()
    ids = np.full(256, 0xFFFF, "<u2")
    for ch, b in alpha.items(): ids[b] = vocab.get(ch, 0xFFFF)
    m = sorted((vocab[a], vocab[b], vocab[a + b], r) for r, (a, b) in enumerate(merges))
    text, off = b"", [0]
    for t, i in sorted(vocab.items(), key=lambda x: x[1]):
        assert i == len(off) - 1
        text += b"" if i < 3 else bytes(alpha[c] for c in t)
        off.append(len(text))
    out += [ids.tobytes(), np.array(m, "<u2").tobytes(), struct.pack(f"<{len(vocab) + 1}I", *off), text]
    body = b"".join(map(pad, out))
    return b"DOM1" + struct.pack("<8i", cfg["D"], cfg["H"], cfg["L"], cfg["NH"], len(vocab), cfg["S"], len(m), 36 + len(body)) + body


if __name__ == "__main__":
    c = torch.load(sys.argv[1], map_location="cpu", weights_only=True)
    blob = build(c["cfg"], c["sd"], json.load(open(HERE / "tokenizer.json")))
    if len(blob) > LIMIT: sys.exit("не помещается во flash")
    open(sys.argv[2], "wb").write(blob)
    print(len(blob), "байт из", LIMIT)
