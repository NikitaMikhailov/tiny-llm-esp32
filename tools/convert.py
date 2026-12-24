#!/usr/bin/env python3
"""Чекпойнт llama2.c (float32) + токенизатор -> int8-модель для ESP32.

python3 tools/convert.py stories260K.bin tok512.bin --out model/model.tlm --header src/model_data.h
"""
import argparse, struct
from pathlib import Path
import numpy as np


def quant(m):
    """int8 с отдельным масштабом на строку."""
    s = np.abs(m).max(axis=1) / 127
    s[s == 0] = 1
    return s.astype("<f4").tobytes() + pad(np.rint(m / s[:, None]).astype(np.int8).tobytes())


def pad(b):
    return b + b"\0" * (-len(b) % 4)


def read_checkpoint(raw):
    dim, hidden, layers, heads, kvh, vocab, seq = struct.unpack("<7i", raw[:28])
    shared, vocab = vocab > 0, abs(vocab)
    data, pos = np.frombuffer(raw, "<f4", offset=28), 0

    def take(*shape):
        nonlocal pos
        n = int(np.prod(shape))
        if pos + n > len(data):
            raise SystemExit("чекпойнт короче, чем ожидалось")
        pos += n
        return data[pos - n:pos].reshape(shape)

    hs = dim // heads
    kvd = hs * kvh
    w = {"emb": take(vocab, dim), "rms_att": take(layers, dim), "wq": take(layers, dim, dim),
         "wk": take(layers, kvd, dim), "wv": take(layers, kvd, dim), "wo": take(layers, dim, dim),
         "rms_ffn": take(layers, dim), "w1": take(layers, hidden, dim), "w2": take(layers, dim, hidden),
         "w3": take(layers, hidden, dim), "rms_final": take(dim)}
    take(seq, hs)  # старые таблицы RoPE, не нужны
    w["cls"] = w["emb"] if shared else take(vocab, dim)
    if pos != len(data):
        raise SystemExit(f"в чекпойнте лишние данные: {len(data) - pos} чисел")
    return (dim, hidden, layers, heads, kvh, vocab, seq), shared, w


def read_vocab(raw, n):
    pos, out = 4, []
    for _ in range(n):
        score, ln = struct.unpack_from("<fi", raw, pos)
        pos += 8
        out.append((score, raw[pos:pos + ln]))
        if len(out[-1][1]) != ln or ln > 255:
            raise SystemExit("токенизатор не подходит к модели")
        pos += ln
    return out


def build(ckpt, tok):
    cfg, shared, w = read_checkpoint(ckpt)
    f = lambda a: a.astype("<f4").tobytes()
    out = [b"TLM1", struct.pack("<8i", *cfg, int(shared)), quant(w["emb"])]
    for i in range(cfg[2]):
        out += [f(w["rms_att"][i]), *(quant(w[k][i]) for k in ("wq", "wk", "wv", "wo")),
                f(w["rms_ffn"][i]), *(quant(w[k][i]) for k in ("w1", "w2", "w3"))]
    out.append(f(w["rms_final"]))
    if not shared:
        out.append(quant(w["cls"]))
    for score, s in read_vocab(tok, cfg[5]):
        out.append(struct.pack("<fB", score, len(s)) + s)
    return b"".join(out)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("checkpoint", type=Path)
    ap.add_argument("tokenizer", type=Path)
    ap.add_argument("--out", type=Path, default=Path("model/model.tlm"))
    ap.add_argument("--header", type=Path)
    a = ap.parse_args()
    ckpt = a.checkpoint.read_bytes()
    blob = build(ckpt, a.tokenizer.read_bytes())
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(blob)
    if a.header:
        rows = (",".join(map(str, blob[i:i + 32])) for i in range(0, len(blob), 32))
        a.header.write_text("// Создано tools/convert.py\n#pragma once\n#include <stdint.h>\n"
                            f"static const unsigned model_data_len = {len(blob)};\n"
                            "alignas(16) static const uint8_t model_data[] = {\n" + ",\n".join(rows) + "};\n")
    print(f"{len(ckpt)} -> {len(blob)} байт")
