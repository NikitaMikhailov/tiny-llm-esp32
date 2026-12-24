"""Собирает папки для Hugging Face: build/hf/model и build/hf/dataset.
uv run --with torch --with safetensors --with pyarrow --with numpy python tools/hf.py"""
import collections, json, random, shutil, sys
from pathlib import Path
import pyarrow as pa, pyarrow.parquet as pq, torch
from safetensors.torch import save_file
root = Path(__file__).parent.parent; sys.path.insert(0, str(root / "domovoy"))
from data import World

out = root / "build/hf"; shutil.rmtree(out, ignore_errors=True); M, D = out / "model", out / "dataset"
for d in (M, D / "dialogs", D / "exam"): d.mkdir(parents=True, exist_ok=True)

c = torch.load(root / "domovoy/model.pt", map_location="cpu", weights_only=True); g, sd = c["cfg"], {k: v.contiguous() for k, v in c["sd"].items()}
save_file(sd, M / "model.safetensors", metadata={"format": "pt"})
(M / "config.json").write_text(json.dumps(dict(model_type="tikhon", vocab_size=g["V"], dim=g["D"], hidden=g["H"], n_layers=g["L"], n_heads=g["NH"],
    context=g["S"], levels=g["levels"], emb_levels=g["emb_levels"], n_params=sum(v.numel() for v in sd.values())), indent=2) + "\n")
for a in ("domovoy/tokenizer.json", "model/domovoy.bin", "hf/model/README.md", "hf/model/tikhon.py", "LICENSE"): shutil.copy(root / a, M)

lines = lambda f: [l for l in (root / f"domovoy/{f}.txt").read_text().splitlines() if l and l[0] != "#"]
q = [dict(question=l.split("|")[0], topics=l.split("|")[1].split(), exam=f) for f in ("exam", "exam2", "exam3", "exam_sos") for l in lines(f)]
w = World(); stats = {}
def rows(n, seed, held):
    r, z = random.Random(seed), []
    while len(z) < n:
        d = w.talk.sample(r, held=held, noise=not held)
        if any(t[3] == "slip" for t in d): continue  # нарочно ошибочные ответы нужны только нашему обучению
        z.append(dict(messages=[m for t in d for m in (dict(role="user", content=t[0]), dict(role="assistant", content=t[1]))], kinds=[t[3] for t in d]))
    return z
for name, n, seed, held in (("train", 100000, 1, False), ("validation", 2000, 2, True)):
    z = stats[name] = rows(n, seed, held); pq.write_table(pa.Table.from_pylist(z), D / f"dialogs/{name}.parquet", compression="zstd")
t = [dict(turns=a.split(" / "), expect=b) for a, b in (l.split(" => ") for l in lines("exam_dialog"))]
for name, z in (("questions", q), ("dialogs", t)): pq.write_table(pa.Table.from_pylist(z), D / f"exam/{name}.parquet")
ask = {k: {m["content"] for x in z for m in x["messages"][::2]} for k, z in stats.items()}
kinds = collections.Counter(k for x in stats["train"] for k in x["kinds"])
table = "| Часть | Диалогов | Вопросов | Разных вопросов |\n|---|---|---|---|\n" + "\n".join(
    f"| `{k}` | {len(z)} | {sum(len(x['kinds']) for x in z)} | {len(ask[k])} |" for k, z in stats.items()) + f"\n| `exam` | - | {len(q)} | {len(q)} |\n| `exam_dialogs` | {len(t)} | {sum(len(x['turns']) for x in t)} | - |"
(D / "README.md").write_text((root / "hf/dataset/README.md").read_text().replace("@STATS@", table)); shutil.copy(root / "LICENSE", D)
print(table); print(dict(kinds)); print("вопросов validation, которые есть и в train:", len(ask["train"] & ask["validation"]), "из", len(ask["validation"]))
assert not w.exam & ask["train"]; print("общие с validation, например:", sorted(ask["train"] & ask["validation"])[::20])
