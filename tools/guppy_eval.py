import sys, time
from pathlib import Path
import numpy as np
from tokenizers import Tokenizer
sys.path.insert(0, str(Path(__file__).parent))
from guppy import *

tk = Tokenizer.from_file("model/guppy/tokenizer.json")
V = len(tk.get_vocab())
w = load("model/guppy/pytorch_model.bin", V)
print("параметров", sum(v.size for v in w.values()), "словарь", V)
Q = ["hi guppy", "are you hungry", "what is the meaning of life", "tell me a joke", "goodnight guppy", "how are you today",
     "do you like the water", "what do you think about cats", "are you lonely", "i am sad today", "what is your name",
     "do you sleep", "what did you eat", "can you swim fast", "what color are you", "do you know what the internet is",
     "i cleaned your tank", "is the water cold", "who is your best friend", "do you dream", "i brought you food",
     "what is outside the tank", "are you smart", "do you love me", "it is raining", "what do you do all day",
     "i got a new job", "do you like music", "what are you afraid of", "how old are you", "why is the sky blue", "tell me about bubbles"]
fmt = lambda q: tk.encode(f"<|im_start|>user\n{q}<|im_end|>\n<|im_start|>assistant\n").ids


def gen(w, prompts, temp=0., kv=0, n=48, seed=0):
    r = np.random.default_rng(seed)
    seqs = [list(p) for p in prompts]; done = [False] * len(seqs)
    for _ in range(n):
        T = max(map(len, seqs)); ids = np.zeros((len(seqs), T), int)
        for i, s in enumerate(seqs): ids[i, :len(s)] = s
        lg = forward(w, ids, kv)
        for i, s in enumerate(seqs):
            if done[i]: continue
            l = lg[i, len(s) - 1]
            if temp: l = l / temp + r.gumbel(size=V)
            t = int(l.argmax()); s.append(t); done[i] = t == 2
        if all(done): break
    return seqs


if __name__ == "__main__":
    P = [fmt(q) for q in Q]
    t = time.time(); ref = gen(w, P); smp = gen(w, P, .7); print(f"эталон {time.time()-t:.0f} с")
    print("длины вопрос+ответ:", sorted(map(len, smp))[::6], max(map(len, smp)))
    seqs = ref + smp
    T = max(map(len, seqs)); ids = np.zeros((len(seqs), T), int); m = np.zeros((len(seqs), T), bool)
    for i, s in enumerate(seqs):
        ids[i, :len(s)] = s; m[i, len(P[i % len(P)]) - 1:len(s) - 1] = 1
    lsm = lambda x: x - np.log(np.exp(x - x.max(-1, keepdims=True)).sum(-1, keepdims=True)) - x.max(-1, keepdims=True)
    lr = lsm(forward(w, ids)[m]); pr = np.exp(lr)

    def score(name, q, kv=0, show=False):
        l = lsm(forward(q, ids, kv)[m])
        print(f"{name:26s} KL {(pr*(lr-l)).sum(-1).mean():.4f}  тот же токен {(l.argmax(-1)==lr.argmax(-1)).mean():.1%}", flush=True)
        if show:
            for a, b, c in list(zip(Q, ref, gen(q, P, 0, kv)))[:10]:
                n = len(fmt(a)); print("  Q:", a, "\n    float:", tk.decode(b[n:]).strip(), "\n    сжат. :", tk.decode(c[n:]).strip())

    for kv in (8, 4, 3): score(f"float, KV {kv} бит", w, kv)
    cache = {(k, b): deq(*quant(w[k], b)) for k in mats() for b in (6, 8, 16)}
    mk = lambda f: {**w, **{k: cache[k, f(k)] for k in mats()}}
    score("всё 16 уровней", mk(lambda k: 16), 4)
    score("всё 8 уровней", mk(lambda k: 8), 4)
    score("8, а FFN 6 (на плате)", mk(lambda k: 6 if "ffn" in k else 8), 3, True)
