"""Домовой Тихон без платы.  pip install torch numpy safetensors "tokenizers<1" huggingface_hub
python tikhon.py                      - чат
python tikhon.py "Где мои тапки?"     - один вопрос
Из кода: t = Tikhon(); t.say("Привет, меня зовут Никита"); t.say("А как меня зовут?"); t.reset()"""
import json, re, sys
from pathlib import Path
import torch, torch.nn.functional as F
from safetensors.torch import load_file
from tokenizers import Tokenizer

REPO = "NikitaMikhailov/tikhon-domovoy-4m"
ASK, ROOM = 48, 36                 # столько последних токенов вопроса он слышит; столько места держим под ответ
STEP = {4: .4979, 8: .2930}        # шаг сетки относительно rms строки


def quant(w, levels):
    """В файле лежат обучаемые веса; работает модель на округлённых: 4 уровня (2 бита) или 8 (3 бита)."""
    s = w.pow(2).mean(1, keepdim=True).sqrt() * STEP[levels] + 1e-9
    return (2 * torch.floor(w / s / 2) + 1).clamp(1 - levels, levels - 1) * s


def kv3(x):
    """Ключи и значения внимания хранятся в 3 битах, как на плате."""
    s = x.abs().amax(-1, keepdim=True) / 3 + 1e-9
    s = torch.exp2(torch.ceil(torch.log2(s) * 16) / 16)
    return (x / s).round() * s


def norm(q):
    return " ".join(re.sub(r"[^a-zа-я0-9]+", " ", q.lower().replace("ё", "е")).split()) or "?"


class Tikhon:
    def __init__(self, path=None):
        here = Path(path or Path(__file__).parent)
        if not (here / "model.safetensors").exists():
            from huggingface_hub import snapshot_download
            here = Path(snapshot_download(path or REPO))
        self.cfg = c = json.loads((here / "config.json").read_text())
        self.w = {k: quant(v, c["emb_levels"] if k.startswith("tok_emb") else c["levels"])
                  if v.dim() == 2 and not k.startswith("pos_emb") else v for k, v in load_file(here / "model.safetensors").items()}
        self.tok = Tokenizer.from_file(str(here / "tokenizer.json"))
        self.talk = []

    @torch.no_grad()
    def logits(self, ids):
        w, T = self.w, len(ids)
        lin = lambda n, x: F.linear(x, w[n + ".weight"], w[n + ".bias"])
        ln = lambda n, x: F.layer_norm(x, x.shape[-1:], w[n + ".weight"], w[n + ".bias"])
        x = w["tok_emb.weight"][ids] + w["pos_emb.weight"][:T]
        for i in range(self.cfg["n_layers"]):
            b = f"blocks.{i}."
            q, k, v = lin(b + "qkv", ln(b + "norm1", x)).view(T, 3, self.cfg["n_heads"], -1).permute(1, 2, 0, 3)
            a = F.scaled_dot_product_attention(q, kv3(k), kv3(v), is_causal=True)
            x = x + lin(b + "out", a.transpose(0, 1).reshape(T, -1))
            x = x + lin(b + "down", F.relu(lin(b + "up", ln(b + "norm2", x))))
        return w["tok_emb.weight"] @ ln("norm", x[-1])

    def encode(self, q):
        """[1] вопрос [2] ответ [2] [1] вопрос [2]; лишние старые реплики отбрасываются."""
        ask = lambda z: [1, *self.tok.encode(norm(z)).ids[-ASK:], 2]
        past = [[*ask(a), *self.tok.encode(b.lower()).ids, 2] for a, b in self.talk]
        while past and sum(map(len, past)) + len(ask(q)) > self.cfg["context"] - ROOM: past.pop(0)
        return [t for p in past for t in p] + ask(q)

    def say(self, q, temperature=.5, top_k=50, generator=None):
        ids = self.encode(q); n = len(ids)
        while len(ids) < self.cfg["context"]:
            l = self.logits(ids)
            if temperature > 0:
                v, i = l.topk(top_k); t = int(i[torch.multinomial((v / temperature).softmax(-1), 1, generator=generator)])
            else: t = int(l.argmax())
            if t < 3: break
            ids.append(t)
        a = self.tok.decode(ids[n:]).strip()
        a = re.sub(r"(^|[.!?]\s*)([а-яё])", lambda m: m[1] + m[2].upper(), a)  # обучен на маленьких буквах
        self.talk.append((q, a)); return a

    def reset(self): self.talk = []


if __name__ == "__main__":
    t = Tikhon()
    if len(sys.argv) > 1: print(t.say(" ".join(sys.argv[1:]))); sys.exit()
    print("Тихон слушает. /new - начать сначала, Ctrl+D - уйти.")
    while True:
        try: q = input("> ").strip()
        except (EOFError, KeyboardInterrupt): print(); break
        if q == "/new": t.reset()
        elif q: print(t.say(q))
