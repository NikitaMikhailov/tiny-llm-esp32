"""Обучение домового. Веса с первого шага видят то же сжатие, что на плате.
python domovoy/train.py --out runs/x --levels 4 --steps 3000"""
import argparse, json, math, random, re, time
from pathlib import Path
import numpy as np, torch, torch.nn as nn, torch.nn.functional as F
from tokenizers import Tokenizer, models, pre_tokenizers, decoders, trainers
from data import World, norm, sentences

HERE = Path(__file__).parent
ASK = 48; ROOM = 36  # домовой слышит столько последних токенов вопроса, kMaxQuestion в guppy.h
STEP = {3: 1.224, 4: .4979, 8: .2930}  # множитель к rms строки, лучший для нормального распределения


def grid(z, levels):
    if levels == 3: return z.round().clamp(-1, 1)
    m = levels - 1                       # 4: -3 -1 1 3;  8: -7 .. 7
    return (2 * torch.floor(z / 2) + 1).clamp(-m, m)


def quant(w, levels):
    if not levels: return w
    s = w.detach().pow(2).mean(1, keepdim=True).sqrt() * STEP[levels] + 1e-9
    return w + (grid(w / s, levels) * s - w).detach()


def kv3(x):
    with torch.no_grad():
        s = x.abs().amax(-1, keepdim=True) / 3 + 1e-9
        s = torch.exp2(torch.ceil(torch.log2(s) * 16) / 16)
        q = (x / s).round() * s
    return x + (q - x).detach()


class Net(nn.Module):
    def __init__(s, V, D=320, H=960, L=6, NH=5, S=128, levels=4, emb_levels=8, drop=.1):
        super().__init__()
        s.cfg = dict(V=V, D=D, H=H, L=L, NH=NH, S=S, levels=levels, emb_levels=emb_levels)
        s.levels, s.emb_levels, s.NH, s.drop = levels, emb_levels, NH, drop
        s.tok_emb, s.pos_emb = nn.Embedding(V, D), nn.Embedding(S, D)
        s.blocks = nn.ModuleList(nn.ModuleDict(dict(norm1=nn.LayerNorm(D), qkv=nn.Linear(D, 3 * D), out=nn.Linear(D, D),
                                                   norm2=nn.LayerNorm(D), up=nn.Linear(D, H), down=nn.Linear(H, D))) for _ in range(L))
        s.norm = nn.LayerNorm(D)
        for n, p in s.named_parameters():
            if p.dim() == 2: nn.init.normal_(p, std=.02 / (math.sqrt(2 * L) if n.endswith(("out.weight", "down.weight")) else 1))
            elif n.endswith("bias"): nn.init.zeros_(p)

    def forward(s, ids, last=None):
        lin = lambda m, x: F.linear(x, quant(m.weight, s.levels), m.bias)
        B, T = ids.shape
        E = quant(s.tok_emb.weight, s.emb_levels and s.levels and s.emb_levels)
        dr = lambda x: F.dropout(x, s.drop, s.training)
        x = dr(F.embedding(ids, E) + s.pos_emb.weight[:T])
        for b in s.blocks:
            q, k, v = lin(b.qkv, b.norm1(x)).view(B, T, 3, s.NH, -1).permute(2, 0, 3, 1, 4)
            if s.levels: k, v = kv3(k), kv3(v)
            a = F.scaled_dot_product_attention(q, k, v, is_causal=True)
            x = x + dr(lin(b.out, a.transpose(1, 2).reshape(B, T, -1)))
            x = x + dr(lin(b.down, F.relu(lin(b.up, b.norm2(x)))))
        x = s.norm(x)
        if last is not None: x = x[torch.arange(B, device=x.device), last]
        return F.linear(x, E)


def tokenizer(w, path, V=2048):
    if path.exists(): return Tokenizer.from_file(str(path))
    r = random.Random(0)
    t = Tokenizer(models.BPE()); t.pre_tokenizer = pre_tokenizers.ByteLevel(add_prefix_space=False); t.decoder = decoders.ByteLevel()
    text = [x for _ in range(80000) for x in w.sample(r)[:2]] + ["abcdefghijklmnopqrstuvwxyz", "0123456789", "абвгдежзийклмнопрстуфхцчшщъыьэюяё ,-.:?!"] * 50
    text += [c for c in "абвгдежзийклмнопрстуфхцчшщъыьэюяabcdefghijklmnopqrstuvwxyz"] * 200
    t.train_from_iterator(text, trainers.BpeTrainer(vocab_size=V, special_tokens=["<pad>", "<s>", "</s>"], show_progress=False))
    t.save(str(path)); return t


def make_talks(w, tok, n, seed, S):
    """Строка = разговор: [1] вопрос [2] ответ [2] ... и вес каждого токена: 0 не учим, 1 вопрос, 2 ответ."""
    r = random.Random(seed); talks = [w.talk.sample(r) for _ in range(n)]
    enc = lambda k: iter(tok.encode_batch([t[k] for d in talks for t in d]))
    Q, A = enc(0), enc(1); x, y = np.zeros((n, S), np.uint16), np.zeros((n, S), np.uint8); ln = np.zeros(n, np.int32)
    for i, d in enumerate(talks):
        p, full = 0, False
        for t in d:
            q, a = next(Q).ids[-ASK:], next(A).ids; m = len(q) + len(a) + 3
            full |= p + m > S
            if full: continue
            x[i, p:p + m] = [1, *q, 2, *a, 2]; y[i, p + 1:p + len(q) + 2] = 1; y[i, p + len(q) + 2:p + m] = 2 if t[2] else 0; p += m
        ln[i] = p
    return x, y, ln


def make(w, tok, n, seed):
    """[1] вопрос [2] ответ [2]; возвращает токены, длины вопроса и полные длины."""
    r = random.Random(seed)
    qs, as_ = zip(*(w.sample(r)[:2] for _ in range(n)))
    Q, A = tok.encode_batch(list(qs)), tok.encode_batch(list(as_))
    rows = [[1, *q.ids[-ASK:], 2, *a.ids, 2] for q, a in zip(Q, A)]
    T = max(map(len, rows)); x = np.zeros((n, T), np.int32)
    for i, z in enumerate(rows): x[i, :len(z)] = z
    return x, np.array([min(len(q.ids), ASK) + 1 for q in Q]), np.array([len(z) for z in rows])


@torch.no_grad()
def generate(net, tok, qs, temp=.5, seed=0, cap=40):
    net.eval(); dev = next(net.parameters()).device
    g = torch.Generator().manual_seed(seed)
    one = lambda q: [1, *tok.encode(norm(q)).ids[-ASK:], 2]
    # q - вопрос или (история [(вопрос, ответ)...], вопрос)
    rows = []
    for q in qs:
        h, q = ([], q) if isinstance(q, str) else q
        h, z = [[*one(a), *tok.encode(b.lower()).ids, 2] for a, b in h], one(q)
        while h and sum(map(len, h)) + len(z) > net.cfg["S"] - ROOM: h = h[1:]
        rows.append([t for x in h for t in x] + z)
    n = torch.tensor([len(z) for z in rows]); S = net.cfg["S"]
    x = torch.zeros(len(rows), S, dtype=torch.long)
    for i, z in enumerate(rows): x[i, :len(z)] = torch.tensor(z)
    start, done, idx = n.clone(), torch.zeros(len(rows), dtype=bool), torch.arange(len(rows))
    for _ in range(cap):
        l = net(x[:, :int(n.max())].to(dev), (n - 1).to(dev)).float().cpu()
        if temp: 
            v, i = l.topk(40); t = i.gather(1, torch.multinomial((v / temp).softmax(-1), 1, generator=g))[:, 0]
        else: t = l.argmax(-1)
        done |= (t == 2) | (n >= S - 1)
        x[idx[~done], n[~done]] = t[~done]; n = n + (~done).long()
        if done.all(): break
    return [tok.decode(x[i, start[i]:n[i]].tolist()).strip() for i in range(len(rows))]


class Judge:
    """Ответ по теме = каждая его фраза есть среди фраз этой темы. Целый = каждая фраза вообще существует."""
    def __init__(s, w):
        s.by, r = {}, random.Random(5)
        for t in w.topics:
            z = set()
            for g in w.a[t]:
                for a in g:
                    for _ in range(80 if "{%" in a else 1): z |= set(sentences(" ".join(w.fill("", a, r)[1].split()).lower()))
            s.by[t] = z
        s.all = set().union(*s.by.values())

    def __call__(s, a, topics):
        p = sentences(a); ok = bool(p) and "".join(p).replace(" ", "") == a.replace(" ", "")
        return ok and any(all(x in s.by[t] for x in p) for t in topics), ok and all(x in s.all for x in p)


def evaluate(net, tok, w, judge, n=600):
    r = random.Random(99)
    held = [w.sample(r, held=True, noise=False) for _ in range(n)]
    exs = {k: [l.split("|") for l in (HERE / f"{k}.txt").read_text().splitlines() if l and l[0] != "#"] for k in ("exam", "exam2", "exam3", "exam_sos")}
    res, out = {}, []
    for name, qs, ts in [("held", [h[0] for h in held], [[h[2]] for h in held])] + [(k, [e[0] for e in ex] * 4, [e[1].split() for e in ex] * 4) for k, ex in exs.items()]:
        a = generate(net, tok, qs); j = [judge(x, t) for x, t in zip(a, ts)]
        res[name + "_topic"], res[name + "_whole"] = (round(100 * sum(k[i] for k in j) / len(j), 1) for i in (0, 1))
        if name != "held": out += [(("  " if k[0] else "✗ ") + q, x) for q, x, k in zip(qs, a, j)][:len(qs) // 4]
    return res, out


def talk_scores(net, tok, w, judge, n=900):
    """Отдельно по видам продолжений; формулировки и часть имён не встречались в обучении."""
    r, qs, ck = random.Random(7), [], []
    while len(qs) < n:
        d = w.talk.sample(r, held=True, noise=False, turns=r.choice((2, 3, 4)))
        if d[-1][3] in ("fact", "slip"): continue
        qs.append(([(q, a) for q, a, *_ in d[:-1]], d[-1][0])); ck.append(d[-1][3:])
    res = {}
    for x, (k, v), (h, q) in zip(generate(net, tok, qs), ck, qs):
        p = sentences(x)
        ok = (judge(x, [v])[0] if k in ("plain", "unknown") else judge(x, [v])[0] and x != h[-1][1] if k == "more" else bool(p) and all(z in v for z in p) if k in ("why", "next")
              else bool(re.search(rf"(?<![а-я]){re.escape(v)}(?![а-я])", x)) and (k != "right" or x.startswith(("верно", "угадал", "твоя"))) and (k != "wrong" or x.startswith(("не то", "мимо", "нет"))))
        if k == "recall": k = "recall_new" if v in w.talk.lists["имена_экзамен"] else k
        res.setdefault(k, []).append(ok)
    out, talks = [], [l.split(" => ") for l in (HERE / "exam_dialog.txt").read_text().splitlines() if l and l[0] != "#"]
    hist, turns = [[] for _ in range(len(talks) * 4)], [t.split(" / ") for t, _ in talks] * 4
    for i in range(max(map(len, turns))):
        go = [j for j, t in enumerate(turns) if i < len(t)]
        for j, x in zip(go, generate(net, tok, [(hist[j], turns[j][i]) for j in go], seed=i)): hist[j].append((turns[j][i], x))
    good = [bool(re.search(e, h[-1][1])) for h, (_, e) in zip(hist, talks * 4)]
    for h, g in list(zip(hist, good))[:len(talks)]: out.append(("  " if g else "✗ ") + " / ".join(f"{q} -> {x}" for q, x in h))
    return {k: f"{100 * sum(v) / len(v):.0f}/{len(v)}" for k, v in sorted(res.items())} | dict(exam_dialog=round(100 * sum(good) / len(good), 1)), out


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--out", type=Path, required=True); p.add_argument("--init", type=Path, help="продолжить с готовой модели"); p.add_argument("--levels", type=int, default=4); p.add_argument("--steps", type=int, default=3000)
    p.add_argument("--tokens", type=int, default=7500, help="токенов в пачке"); p.add_argument("--lr", type=float, default=1e-3); p.add_argument("--pool", type=int, default=300000)
    for k, v in dict(D=320, H=640, L=4, NH=5, S=128).items(): p.add_argument("--" + k, type=int, default=v)
    a = p.parse_args(); a.out.mkdir(parents=True, exist_ok=True)
    w = World(); tok = tokenizer(w, HERE / "tokenizer.json"); t0 = time.time()
    X, Y, n = make_talks(w, tok, a.pool, 1, a.S); order = np.argsort(n, kind="stable")
    print(f"данные {time.time() - t0:.0f} с, словарь {tok.get_vocab_size()}, длина средняя {n.mean():.1f} макс {n.max()}", flush=True)
    torch.manual_seed(0); rng = np.random.default_rng(0)
    dev = "mps" if torch.backends.mps.is_available() else "cpu"
    net = Net(tok.get_vocab_size(), a.D, a.H, a.L, a.NH, a.S, levels=a.levels).to(dev)
    print("параметров", sum(x.numel() for x in net.parameters()), dev, flush=True)
    if a.init:
        sd = torch.load(a.init, map_location=dev)["sd"]; k = sd["pos_emb.weight"]
        if len(k) < a.S: sd["pos_emb.weight"] = torch.cat([k, k[-(a.S - len(k)):]])  # новые места начинают как соседние
        net.load_state_dict(sd)
    dec = [x for x in net.parameters() if x.dim() == 2]
    opt = torch.optim.AdamW([dict(params=dec, weight_decay=.05), dict(params=[x for x in net.parameters() if x.dim() < 2], weight_decay=0)], lr=a.lr, betas=(.9, .98))
    t0, judge = time.time(), Judge(w)
    save = lambda: torch.save(dict(cfg=net.cfg, sd=net.state_dict()), a.out / "model.pt")
    for i in range(1, a.steps + 1):
        lr = a.lr * min(1, i / 200) * (.02 + .98 * .5 * (1 + math.cos(math.pi * i / a.steps)))
        for g in opt.param_groups: g["lr"] = lr
        # разговоры похожей длины вместе, чтобы не считать пустоту
        c = rng.integers(0, len(X)); lo = min(max(0, c - 2000), max(0, len(X) - 4000)); T = (int(n[order[min(lo + 3999, len(X) - 1)]]) + 15) // 16 * 16
        b = order[rng.integers(lo, min(lo + 4000, len(X)), a.tokens // T)]
        x, wt = X[b, :T].astype(np.int64), np.array([0, .1, 1], np.float32)[Y[b, 1:T]]
        x, wt = torch.from_numpy(x).to(dev), torch.from_numpy(wt).to(dev)
        net.train(); l = net(x[:, :-1])
        loss = (F.cross_entropy(l.flatten(0, 1), x[:, 1:].flatten(), reduction="none") * wt.flatten()).sum() / wt.sum()
        opt.zero_grad(set_to_none=True); loss.backward(); nn.utils.clip_grad_norm_(net.parameters(), 1.); opt.step()
        if i in (20, 100) or i % 500 == 0: print(f"шаг {i} loss {loss.item():.3f} {(time.time() - t0) / i * 1000:.0f} мс/шаг", flush=True)
        if i % 2000 == 0 and i < a.steps: save(); print("проверка", evaluate(net, tok, w, judge)[0], talk_scores(net, tok, w, judge)[0], flush=True)
    save()
    r, ex = evaluate(net, tok, w, judge); r2, talks = talk_scores(net, tok, w, judge); r.update(r2)
    r.update(vars(a), out=str(a.out), init=str(a.init), minutes=round((time.time() - t0) / 60, 1)); (a.out / "result.json").write_text(json.dumps(r, ensure_ascii=False))
    print(json.dumps(r, ensure_ascii=False)); print("\n".join(f"  {q}  ->  {x}" for q, x in ex)); print("\n".join(talks))
