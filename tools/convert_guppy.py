"""GuppyLM -> модель из 6 и 8 уровней для ESP32.
uv run --with numpy python tools/convert_guppy.py model/guppy/pytorch_model.bin model/guppy/tokenizer.json model/guppy.bin"""
import json, struct, sys
import numpy as np
from guppy import *

LIMIT = 0x2FB000  # раздел model в partitions_guppy.csv


def levels_for(name):
    return 6 if "ffn." in name else 8


def pad(b):
    return b + b"\0" * (-len(b) % 4)


def pack(c, levels):
    """Блок столбцов за блоком, внутри блока строка за строкой (см. rows6 и rows8 в guppy.cpp)."""
    r = c.shape[0]
    if levels == 6:  # три веса в байте, 12 столбцов в слове
        g = c.reshape(r, -1, 4, 3).astype(np.uint8)
        g = g[..., 0] + 6 * g[..., 1] + 36 * g[..., 2]
    else:  # 32 столбца в трёх словах
        p = c.reshape(r, -1, 16, 2).astype("<u4")
        p = p[..., 0] | p[..., 1] << 3
        g = np.stack([sum(p[..., 5 * k + i] << (6 * i) for i in range(5)) | (p[..., 15] >> (2 * k) & 3) << 30 for k in range(3)], -1)
    return g.transpose(1, 0, 2).tobytes()


def byte_alphabet():
    bs = [*range(33, 127), *range(161, 173), *range(174, 256)]
    cs, n = bs[:], 0
    for b in range(256):
        if b not in bs:
            bs.append(b); cs.append(256 + n); n += 1
    return {chr(c): b for b, c in zip(bs, cs)}


def build(w, tok):
    """-> (файл, веса после сжатия для эталона)"""
    vocab, merges = tok["model"]["vocab"], tok["model"]["merges"]
    V, q = len(vocab), dict(w)
    f = lambda a: a.astype("<f4").tobytes()

    def mat(name):
        c, s, book = quant(w[name], levels_for(name))
        q[name] = deq(c, s, book)
        return struct.pack("<i", levels_for(name)) + book.tobytes().ljust(16, b"\0") + f(s) + pack(c, levels_for(name))

    out = [mat("tok_emb.weight")]
    pe = w["pos_emb.weight"]
    s = np.abs(pe).max(1) / 127 + 1e-12
    pi = np.rint(pe / s[:, None]).astype(np.int8)
    q["pos_emb.weight"] = (pi * s[:, None]).astype(np.float32)
    out += [f(s), pi.tobytes()]
    for i in range(L):
        for m, n in (("attn.qkv", "norm1"), ("attn.out", None), ("ffn.up", "norm2"), ("ffn.down", None)):
            p = f"blocks.{i}."
            if n:
                out += [f(w[p + n + ".weight"]), f(w[p + n + ".bias"])]
            out += [mat(p + m + ".weight"), f(w[p + m + ".bias"])]
    out += [f(w["norm.weight"]), f(w["norm.bias"])]

    alpha = byte_alphabet()
    ids = np.full(256, 0xFFFF, "<u2")
    for ch, b in alpha.items():
        ids[b] = vocab.get(ch, 0xFFFF)
    m = sorted((vocab[a], vocab[b], vocab[a + b], r) for r, (a, b) in enumerate(merges))
    out += [ids.tobytes(), np.array(m, "<u2").tobytes()]
    text, off = b"", [0]
    for t, i in sorted(vocab.items(), key=lambda x: x[1]):
        assert i == len(off) - 1
        text += b"" if i < 3 else bytes(alpha[c] for c in t)
        off.append(len(text))
    out += [struct.pack(f"<{V + 1}I", *off), text]
    body = b"".join(map(pad, out))
    return b"GUP3" + struct.pack("<8i", D, H, L, NH, V, S, len(m), 36 + len(body)) + body, q


if __name__ == "__main__":
    tok = json.load(open(sys.argv[2]))
    blob, _ = build(load(sys.argv[1], len(tok["model"]["vocab"])), tok)
    open(sys.argv[3], "wb").write(blob)
    print(f"{len(blob)} байт из {LIMIT} ({len(blob) / LIMIT:.1%})")
    if len(blob) > LIMIT:
        sys.exit("не помещается во flash")
