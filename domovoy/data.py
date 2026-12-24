"""Диалоги домового из world.txt. python domovoy/data.py - показать примеры и статистику."""
import random, re, zlib
from pathlib import Path

FILL = ["слушай", "скажи", "а", "ну", "эй", "дед", "тихон", "домовой", "скажи мне", "а скажи", "слушай дед", "вот", "интересно", "слушай тихон", "представляешь", "кстати", "короче", "знаешь", "дедушка", "дедуля", "ой", "ну что", "так", "и", "смотри", "а вот"]
TAIL = ["дед", "тихон", "домовой", "а", "скажи", "пожалуйста", "сегодня", "сейчас"]
INSERT = "вообще же там ведь опять совсем наверное просто сейчас тут уже еще все таки случайно кажется типа реально действительно".split()
SAME = [w.split("|") for w in """очень|сильно|ужасно|так|прям|совсем|жутко
сегодня|сейчас|нынче|щас
почему|чего|зачем|отчего
что|чего|че|шо
хочешь|будешь|желаешь
любишь|уважаешь|обожаешь
расскажи|поведай|скажи|давай
где|куда
привет|здравствуй|здорово
дедушка|дедуля|дед|тихон|старик|домовой
дома|в доме|в квартире|у нас
кот|котик|кошка|котяра
собака|пес|псина|собачка
опять|снова|вновь
сломался|поломался|накрылся
я|мы
мне|нам
мой|наш
купил|приобрел|притащил
думаешь|скажешь|считаешь
знаешь|слышал|помнишь
можешь|умеешь
сейчас|теперь
плохой|ужасный|паршивый
хороший|отличный|славный
какой|какой же|что за
как|как же|как там""".splitlines()]
SAME = {w[0]: w[1:] for w in reversed(SAME)}
URGENT = ("беда", "опасность")  # важнее любого другого вопроса рядом
FRAMES = """*|*|*|опять *|у нас *|вчера *|сегодня *|* и что теперь делать|представляешь *|* вот такие дела|мы тут *|наконец то *
* что скажешь|* целый день|весь вечер *|* а ты как думаешь|я *|* у меня|мне бы *|у меня *|* сегодня утром|прямо сейчас *|* уже второй день|а *""".replace("\n", "|").split("|")
NEAR = dict(zip("йцукенгшщзхфывапролджэячсмитьбю", "цуевкгнщшхзывфпаорлджэчясимьтюб"))


def norm(q):
    """То же самое делает плата: только буквы и цифры, маленькими, ё = е."""
    return " ".join(re.sub(r"[^a-zа-я0-9]+", " ", q.lower().replace("ё", "е")).split()) or "?"


def split_alt(s):
    out, d, cur = [], 0, ""
    for c in s:
        if c == "|" and d == 0: out.append(cur); cur = ""; continue
        d += (c == "{") - (c == "}"); cur += c
    return out + [cur]


def group(s):
    """Первая {...} верхнего уровня, которая не является словом из списка."""
    i = 0
    while (i := s.find("{", i)) >= 0:
        if s[i + 1] in "%*": i += 1; continue
        d = 0
        for j in range(i, len(s)):
            d += (s[j] == "{") - (s[j] == "}")
            if d == 0: return i, j
        raise ValueError(s)


def exam_questions(here):
    """Вопросы экзаменов: генератор их никогда не выдаёт, даже если они сложились из случайных вставок."""
    return {norm(l.split("|")[0]) for f in ("exam", "exam2", "exam3", "exam_sos") for l in (here / f"{f}.txt").read_text().splitlines() if l and l[0] != "#"}


def expand(s):
    g = group(s)
    if not g: return [s]
    i, j = g
    return [x for a in split_alt(s[i + 1:j]) for x in expand(s[:i] + a + s[j + 1:])]


class World:
    def __init__(self, here=Path(__file__).parent):
        self.exam = exam_questions(here)
        self.q, self.a, self.lists = {}, {}, {}
        cur = None
        for line in "\n".join((here / f).read_text() for f in ("world.txt", "more.txt", "world2.txt", "forms.txt")).splitlines():
            if not line or line.startswith("# "): continue
            if line[0] == "@": cur = line[1:]; self.q.setdefault(cur, []); self.a.setdefault(cur, [])
            elif line[0] == "=": cur = line[1:]; self.lists.setdefault(cur, [])
            elif line.startswith("? ") and cur in self.q: self.q[cur].append(sorted(set(expand(line[2:]))))
            elif line.startswith("~ "): self.q[cur].append(sorted({f.replace("*", k) for k in line[2:].split("|") for f in FRAMES}))
            elif line.startswith("! ") and cur in self.a: self.a[cur].append(sorted(set(expand(line[2:]))))
            else: self.lists[cur].append((line.split("|") * 2)[:2])
        self.topics = list(self.q)
        late = {t for t in self.topics if f"@{t}\n" in (here / "world2.txt").read_text()}
        new = {norm(q) for t in late for g in self.q[t] for q in g}
        for t in self.topics:  # новая тема забирает вопрос у старой
            if t not in late: self.q[t] = [k for g in self.q[t] if (k := [q for q in g if norm(q) not in new])]

        self.talk = Talk(self, here / "dialogs.txt")

    def held(self, topic, q):
        """Каждая восьмая формулировка не попадает в обучение."""
        return topic not in ("да", "нет", "почему", "шум") and zlib.crc32(q.encode()) % 8 == 0

    def fill(self, q, a, r):
        used = {}
        def sub(m):
            k = m[1]; low = k.lower()
            if low not in used: used[low] = r.choice(self.lists[low])
            v = used[low][0 if m.string is q else 1]
            return v[0].upper() + v[1:] if k[0].isupper() else v
        q2 = re.sub(r"\{%([^}]+)\}", sub, q)
        return q2, re.sub(r"\{%([^}]+)\}", sub, a)

    def noisy(self, q, r, facts=False):
        if r.random() < .3: q = r.choice(FILL) + " " + q
        if facts: return q  # имена и числа не портим
        if r.random() < .12: q = q + " " + r.choice(TAIL)
        w = q.split()
        if len(w) > 2 and r.random() < .15: i = r.randrange(len(w) - 1); w[i:i + 2] = w[i + 1], w[i]  # порядок слов свободный
        if len(w) > 3 and r.random() < .15 and w[k := r.randrange(len(w))] not in ("не", "нет"): w.pop(k)
        w = [r.choice(SAME[x]) if x in SAME and r.random() < .12 else x for x in w]
        if len(w) > 1 and r.random() < .2: w.insert(r.randrange(1, len(w) + 1), r.choice(INSERT))
        q = " ".join(w)
        if len(q) > 4 and r.random() < .2:
            i = r.randrange(1, len(q) - 1); c = q[i]
            q = r.choice([q[:i] + q[i + 1:], q[:i] + c + q[i:], q[:i] + q[i + 1] + c + q[i + 2:], q[:i] + NEAR.get(c, c) + q[i + 1:]])
        return q

    def sample(self, r, held=False, noise=True):
        while True:
            t = r.choice(self.topics if held or r.random() > .1 else URGENT)
            pool = r.choices(self.q[t], [min(len(g), 100) ** .5 for g in self.q[t]])[0]
            q = r.choice(pool)
            if self.held(t, q) != held: continue
            q, a = self.fill(q, r.choice(r.choice(self.a[t])), r)
            if noise:
                q = self.noisy(q, r)
                while r.random() < .12:  # две фразы подряд: отвечаем на последнюю
                    t2 = r.choice(self.topics); q2 = r.choice(r.choice(self.q[t2]))
                    if self.held(t2, q2): continue
                    q = self.fill(q2, "", r)[0] + " " + q
                    if t2 in URGENT and t not in URGENT: t, a = t2, r.choice(r.choice(self.a[t2]))
            if norm(q) not in self.exam: return norm(q), " ".join(a.split()).lower(), t


WHY = "почему|а почему|зачем|а зачем|отчего|почему это|почему так|с чего бы|это почему|почему же|и почему|а зачем это|почему это так|с чего это|объясни почему|и зачем".split("|")
MORE = "еще|а еще|давай еще|еще одну|расскажи еще|и что еще|еще что нибудь|другую|а другую|еще разок|еще хочу|скажи еще|давай другую|еще давай|хочу еще|а еще что|еще один|продолжай|что еще|что еще скажешь".split("|")
AGAIN = "что что|повтори|не расслышал|не расслышала|скажи еще раз|что ты сказал|повтори пожалуйста|повтори еще раз|чего чего|я не расслышал|как как|не слышу|еще раз скажи|можешь повторить".split("|")
ABOUT = "о чем мы говорили|о чем мы сейчас говорили|о чем я спрашивал|что я спросил|про что мы говорили|о чем был разговор|что я спрашивал|о чем шла речь|что мы обсуждали|про что я спросил|о чем это мы|напомни о чем мы говорили|на чем мы остановились|о чем я спросил|что было минуту назад".split("|")
YES = "да|давай|хочу|ага|конечно|угу|да давай|хочу еще".split("|")
GUESS = expand("{|это |наверное |может |я думаю |я думаю это |точно |ну это |неужели |это же |а это не |думаю }*{|||| да| угадал| верно| наверное}")
HINT = "подскажи|дай подсказку|намекни|подсказку|подскажи дед|подскажи немного|можно подсказку|дай намек|не знаю подскажи".split("|")
GIVEUP = "сдаюсь|не знаю|скажи ответ|какой ответ|что это|ответ|я сдаюсь|не могу отгадать|понятия не имею|говори уже|и что это|ну и что это|какая отгадка|скажи отгадку|не догадался|не отгадал|я не знаю|сдаемся".split("|")
SILENT = {"беда", "опасность", "да", "нет", "почему", "шум", "незнаю", "начало", "память", "неверно", "вежливо", "англ"}  # тут "еще" и "о чем говорили" не к месту
FACTS = dict(имя=("имена", "как тебя звать"), кот=("клички", "про твоего кота"), пес=("псы", "про твою собаку"), город=("города", "где ты живешь"), возраст=("годы", "про твои годы"), любимое=("еда", "про твою любимую еду"))


class Talk:
    """Разговоры из нескольких реплик (dialogs.txt)."""
    def __init__(self, w, path):
        self.w, sec, cur = w, None, None
        self.lists, self.riddles, self.facts, self.why, self.next, self.label = {}, [], {}, {}, {}, {}
        alts = lambda s: sorted(set(expand(s)))
        for l in path.read_text().splitlines():
            if not l or l.startswith("# "): continue
            if l[0] == "[": sec = l[1:-1]
            elif sec == "загадки": t, a, h = l.split("|"); self.riddles.append((t, a.split(","), h))
            elif l[0] == "&": cur = l[1:]; self.facts[cur] = {}
            elif sec == "факты": self.facts[cur][l[0]] = [x.lower() for x in alts(l[2:])]
            elif sec == "темы":
                if l[0] == "@": cur, self.label[cur] = l[1:].split("|")
                elif l[0] == "^": self.why[cur] = [x.lower() for x in alts(l[2:])]
                elif l[0] == ">": self.next.setdefault(cur, []).append([alts(l[2:]), None])
                else: self.next[cur][-1][1] = [x.lower() for x in alts(l[2:])]
            else: self.lists[sec] = l.split("|")
        assert not (set(self.label) - set(w.topics)), set(self.label) - set(w.topics)
        for f in self.facts.values(): f["?"] = [norm(q) for q in f["?"]]
        ask = {q for f in self.facts.values() for q in f["?"]}
        say = {norm(q.replace("{*}", x)) for k, f in self.facts.items() for q in f["+"] for x in self.lists[FACTS[k][0]]}
        taken = ask | say | set(ABOUT)
        for t in w.topics: w.q[t] = [k for g in w.q[t] if (k := [q for q in g if norm(q) not in taken])]
        w.q["незнаю"] = [f["?"] for f in self.facts.values()]
        w.a["незнаю"] = [expand("{не говорил ты|не сказывал ты|не слыхал от тебя}. {скажи, запомню.|а я и не спрашивал.|скажи, буду знать.}")]
        w.q["начало"] = [ABOUT]; w.a["начало"] = [expand("{ни о чем пока|да не начинали еще}. {ты только пришел.|сам начни.|про тапки можем.}")]
        w.topics += ["незнаю", "начало"]
        w.a["загадка"] = [[x for t, _, _ in self.riddles for x in expand("{слушай|ну, думай|вот тебе}. " + t + ". что это?")]]
        self.follow = {norm(x) for x in WHY + MORE + AGAIN + ABOUT + HINT + GIVEUP} | ask
        self.all = {k: v for k, v in dict(why=WHY, more=MORE, again=AGAIN, about=ABOUT, hint=HINT, giveup=GIVEUP).items()}

    def pick(self, r, xs, held):
        """Каждая восьмая формулировка - только для проверки."""
        for _ in range(400):
            x = r.choice(xs)
            if (zlib.crc32(x.encode()) % 8 == 0) == held: return x
        return r.choice(xs)

    def value(self, r, k, held):
        if held: return r.choice(self.lists["имена_экзамен"] if k == "имя" else self.lists[FACTS[k][0]])
        if k == "возраст" and r.random() < .5: return str(r.randrange(3, 100))
        if k != "возраст" and r.random() < .5:  # выдуманное слово: заучить нельзя, приходится повторять услышанное
            c, v = "бвгджзйклмнпрстфхцчшбвгдклмнрст", "аеиоуыэюяаеиоаеио"
            while True:
                x = r.choice(("", r.choice("аэиоу"))) + "".join(r.choice(c) + r.choice(v) + (r.choice("рлнмстйк") if r.random() < .3 else "") for _ in range(r.choice((1, 2, 2, 2, 3)))) + r.choice(("", "", r.choice("рлнмстдкгв")))
                if len(x) > 2 and x not in self.lists["имена_экзамен"]: return x
        return r.choice(self.lists[FACTS[k][0]])

    def sample(self, r, held=False, noise=True, turns=None):
        """Список (вопрос, ответ, учить ли ответ, вид, что проверять)."""
        while True:
            out = self.draw(r, held, noise, turns)
            if not any(t[0] in self.w.exam for t in out): return out

    def draw(self, r, held, noise, turns):
        w, out, known = self.w, [], {}
        n = turns or r.choices((1, 2, 3, 4, 5, 6), (30, 24, 18, 13, 9, 6))[0]
        topic = riddle = None  # riddle: загадка ещё не разгадана
        N = lambda q, facts=False: norm(w.noisy(q, r, facts) if noise else q)
        P = lambda xs: self.pick(r, xs, held)
        while len(out) < n:
            prev, u, res = out[-1][1] if out else "", r.random(), None
            if riddle and u < .7:
                text, words, hint = riddle; v = r.random()
                if v < .35:
                    q = P(GUESS).replace("*", r.choice(words)); a = r.choice(expand("{верно|угадал|твоя правда}, " + words[0] + ". {голова у тебя светлая.|еще хочешь?|сам бы я дольше думал.}")); kind = "right"; riddle = None
                elif v < .7:
                    bad = [x for x in self.lists["слова"] + [z[1][0] for z in self.riddles] if x not in words and x != "человек"]
                    q = P(GUESS).replace("*", r.choice(bad)); a = r.choice(expand("{не то|мимо|нет, не угадал}. {подумай|подскажу}: " + hint + ".")); kind = "wrong"
                elif v < .82: q = P(HINT); a = r.choice(("подскажу", "слушай")) + ": " + hint + "."; kind = "hint"
                else: q = P(GIVEUP); a = words[0] + " это. " + r.choice(("эх ты.", "учись, пока дед жив.", "а просто же.")); kind = "giveup"; riddle = None
                res = (N(q, kind in ("right", "wrong")), a, True, kind, hint if kind in ("wrong", "hint") else words[0])
            elif topic and topic in self.next and u < (.6 if topic in URGENT else .3):
                qs, as_ = r.choice(self.next[topic]); a = r.choice(as_); res = (N(P(qs)), a, True, "next", [x for y in as_ for x in sentences(y)])
            elif topic == "загадка" and riddle is None and u < .5:
                riddle = z = r.choice(self.riddles); res = (N(P(MORE + YES)), r.choice(("слушай", "ну, думай", "вот тебе")) + ". " + z[0] + ". что это?", True, "more", "загадка")
            elif topic and u < .5:
                kinds = ["why"] * 3 * (topic in self.why) + (["more"] * 2 + ["about"] if topic in self.label and topic not in SILENT and topic != "загадка" else []) + ["again"] * 2 * (len(prev) < 90 and topic != "загадка")
                kind = r.choice(kinds) if kinds else None
                if kind == "why": a = r.choice(self.why[topic]); res = (N(P(WHY)), a, True, kind, [x for y in self.why[topic] for x in sentences(y)])
                elif kind == "more":
                    for _ in range(20):
                        a = w.fill("", r.choice(r.choice(w.a[topic])), r)[1].lower()
                        if not set(sentences(a)) & set(sentences(prev)): break
                    res = (N(P(MORE)), a, True, kind, topic)
                elif kind == "again": res = (N(P(AGAIN)), r.choice(("говорю", "повторяю")) + ": " + prev, True, kind, prev)
                elif kind == "about": res = (N(P(ABOUT)), self.label[topic] + ". " + r.choice(("помню еще.", "склероза у меня нет.", "а что?")), True, kind, self.label[topic])
            elif known and u < .72:
                k = r.choice(list(known)) if r.random() < .8 else r.choice(list(self.facts)); f = self.facts[k]
                if k in known: res = (N(P(f["?"])), r.choice(f["="]).replace("{*}", known[k]), True, "recall", known[k])
                else: res = (N(P(f["?"])), r.choice(w.a["незнаю"][0]), True, "unknown", "незнаю")
                topic = None
            elif u < .8 and r.random() < (.5 if n > 1 else .2):
                k = r.choice(list(self.facts) + ["имя"] * 2); f = self.facts[k]; known[k] = self.value(r, k, held); topic = riddle = None
                res = (N(P(f["+"]).replace("{*}", known[k]), True), r.choice(f["!"]).replace("{*}", known[k]), True, "fact", known[k])
            if res is None:
                q, a, t = w.sample(r, held, noise)
                if out and (q in self.follow or t in ("незнаю", "начало", "почему")): continue
                if known and r.random() < .15:  # "как тебя зовут" и "как меня зовут" - разные вопросы
                    t = r.choice(("имя", "возраст", "где")); q, a = N(P([x for g in w.q[t] for x in g])), r.choice(r.choice(w.a[t])).lower()
                elif r.random() < .12: q, a, t = N(P([x for g in w.q["загадка"] for x in g])), r.choice(w.a["загадка"][0]), "загадка"
                topic, riddle = t, next((z for z in self.riddles if t == "загадка" and z[0] in a), None)
                res = (q, a, True, "plain", t)
                if noise and r.random() < .05 and t not in URGENT:  # плата тоже ошибается: такой ответ видим, но не учим
                    res = (q, w.sample(r)[1], False, "slip", t); topic = riddle = None
            out.append((res[0], " ".join(res[1].split()), *res[2:]))
        return out


def sentences(a): return [x.strip() for x in re.findall(r"[^.!?]+[.!?]+", a)]


if __name__ == "__main__":
    w, r = World(), random.Random(1)
    n = {t: (sum(map(len, w.q[t])), sum(map(len, w.a[t]))) for t in w.topics}
    print("тем", len(n), "вопросов", sum(a for a, _ in n.values()), "ответов", sum(b for _, b in n.values()))
    print("мало спрятанных:", [t for t in w.topics if not any(w.held(t, q) for g in w.q[t] for q in g)])
    for _ in range(14): print(*w.sample(r), sep="  |  ")
    for _ in range(12): print("\n".join(f"    {k:7} {q}  ->  {a}" for q, a, _, k, _ in w.talk.sample(r)), "\n")
    s = {w.sample(r)[:2] for _ in range(60000)}
    ex = [l.split("|") for f in ("exam.txt", "exam2.txt", "exam3.txt", "exam_sos.txt") for l in Path(__file__).with_name(f).read_text().splitlines() if l[0] != "#"]
    assert not (bad := [t for e in ex for t in e[1].split() if t not in w.topics]), bad
    seen = {norm(w.fill(q, "", r)[0]) for t in w.topics for g in w.q[t] for q in g for _ in range(60 if "{%" in q else 1)}
    print("вопросов на экзамене", len(ex), "из них есть в обучении:", [e[0] for e in ex if norm(e[0]) in seen])
    print("разных пар из 60000:", len(s), "длиннейший ответ:", max((a for _, a in s), key=len), "символы:", "".join(sorted({c for q, a in s for c in a})))
