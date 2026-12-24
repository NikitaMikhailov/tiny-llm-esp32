"""GuppyLM в numpy: безопасная загрузка чекпойнта (без torch), эталонный расчёт, квантование."""
import pickle, zipfile
from collections import OrderedDict
import numpy as np

D, H, L, NH, S = 384, 768, 6, 6, 128
HS = D // NH


def load(path, vocab):
    z = zipfile.ZipFile(path)
    root = next(n for n in z.namelist() if n.endswith("data.pkl"))[:-8]

    class U(pickle.Unpickler):  # разрешены только тензоры, никакой код из файла не выполняется
        def find_class(self, mod, name):
            if (mod, name) == ("collections", "OrderedDict"):
                return OrderedDict
            if (mod, name) == ("torch._utils", "_rebuild_tensor_v2"):
                return lambda st, off, size, stride, *a: np.lib.stride_tricks.as_strided(
                    st[off:], size, [s * 4 for s in stride]).copy()
            if (mod, name) == ("torch", "FloatStorage"):
                return "f4"
            raise pickle.UnpicklingError(f"запрещено: {mod}.{name}")

        def persistent_load(self, pid):
            assert pid[0] == "storage" and pid[1] == "f4", pid
            return np.frombuffer(z.read(f"{root}data/{pid[2]}"), "<f4")

    sd = U(z.open(root + "data.pkl")).load()
    sd = sd.get("model_state_dict", sd)
    w = {k: np.asarray(v, np.float32) for k, v in sd.items() if k != "lm_head.weight" and not k.endswith("mask")}
    if "lm_head.weight" in sd:
        assert np.array_equal(sd["lm_head.weight"], sd["tok_emb.weight"])
    w["tok_emb.weight"] = w["tok_emb.weight"][:vocab]
    return w


def mats():
    return ["tok_emb.weight"] + [f"blocks.{i}.{n}.weight" for i in range(L) for n in ("attn.qkv", "attn.out", "ffn.up", "ffn.down")]


def ln(x, g, b):
    x = x - x.mean(-1, keepdims=True)
    return g * x / np.sqrt((x * x).mean(-1, keepdims=True) + 1e-5) + b


def kv_quant(x, bits):  # масштаб на каждую голову
    if not bits:
        return x
    q = 2 ** (bits - 1) - 1
    s = np.abs(x).max(-1, keepdims=True) / q + 1e-12
    s = 2 ** (np.ceil(np.log2(s) * 16) / 16)  # на плате масштаб хранится одним байтом
    return (np.rint(x / s) * s).astype(np.float32)


def forward(w, ids, kv_bits=0, taps=None):
    """ids (B,T) -> logits (B,T,V)."""
    B, T = ids.shape
    x = w["tok_emb.weight"][ids] + w["pos_emb.weight"][:T]
    mask = np.triu(np.full((T, T), -1e9, np.float32), 1)

    def lin(name, x):
        if taps is not None:
            taps.setdefault(name + ".weight", []).append(x.reshape(-1, x.shape[-1]))
        return x @ w[name + ".weight"].T + w[name + ".bias"]

    for i in range(L):
        p = f"blocks.{i}."
        a = lin(p + "attn.qkv", ln(x, w[p + "norm1.weight"], w[p + "norm1.bias"]))
        q, k, v = a.reshape(B, T, 3, NH, HS).transpose(2, 0, 3, 1, 4)
        k, v = kv_quant(k, kv_bits), kv_quant(v, kv_bits)
        s = q @ k.transpose(0, 1, 3, 2) / np.sqrt(HS) + mask
        s = np.exp(s - s.max(-1, keepdims=True)); s /= s.sum(-1, keepdims=True)
        x = x + lin(p + "attn.out", (s @ v).transpose(0, 2, 1, 3).reshape(B, T, D))
        h = np.maximum(lin(p + "ffn.up", ln(x, w[p + "norm2.weight"], w[p + "norm2.bias"])), 0)
        x = x + lin(p + "ffn.down", h)
    return ln(x, w["norm.weight"], w["norm.bias"]) @ w["tok_emb.weight"].T


def quant(m, n, iters=16):
    """codes (r,c) uint8, scale (r,), book (n,) int8. Один словарь из n уровней на матрицу, масштаб на строку."""
    s = m.std(1) + 1e-9
    book = np.linspace(-2.3, 2.3, n) if n < 16 else np.linspace(-3, 3, n)
    for _ in range(iters):
        z = m / s[:, None]
        c = np.searchsorted((book[1:] + book[:-1]) / 2, z)
        for j in range(n):
            t = c == j
            if t.any():
                book[j] = (m * s[:, None])[t].sum() / np.broadcast_to((s * s)[:, None], m.shape)[t].sum()
        book.sort()
        r = book[c]
        s = np.maximum((m * r).sum(1) / ((r * r).sum(1) + 1e-9), 1e-9)
    f = 127 / np.abs(book).max()
    book8 = np.rint(book * f).astype(np.int8)
    s = s / f
    c = np.searchsorted((book8[1:].astype(float) + book8[:-1]) / 2, m / s[:, None])
    return c.astype(np.uint8), s.astype(np.float32), book8


def deq(c, s, book):
    return (book[c] * s[:, None]).astype(np.float32)
