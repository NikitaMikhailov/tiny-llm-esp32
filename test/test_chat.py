"""Имитирует сбой драйвера: USB-пакет (до 64 байт) может прийти много раз подряд."""
import random, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent.parent / "tools"))
from chat import Frames, checksum

for glitch in (0, .05, .2, .5):
    total = lost = wrong = 0
    for seed in range(100):
        r = random.Random(seed)
        words = [bytes(r.choices(b"abc \n>.", k=r.randint(1, 40))) for _ in range(400)]
        stream = b"".join((b"\x02%02x%04x" % (i & 255, checksum(i & 255, w)) + w + b"\x03") * 3 for i, w in enumerate(words))
        f, got, i = Frames(), [], 0
        while i < len(stream):
            n = r.randint(1, 64)
            for _ in range(r.choice([2, 3, 30]) if r.random() < glitch else 1):
                got += f.feed(stream[i:i + n])
            i += n
        it = iter(words)
        wrong += not all(g in it for g in got)  # порядок и содержимое, без лишнего
        total += len(words); lost += len(words) - len(got)
    print(f"повторяется {glitch:.0%} пакетов: потеряно {lost} из {total}, искажённых потоков {wrong}")
    # 50% - заведомо нереальный режим: там допустимо редкое совпадение 16-битной суммы
    assert wrong <= (glitch >= .5) and lost <= total * (0 if glitch == 0 else .001 if glitch <= .05 else .05)
