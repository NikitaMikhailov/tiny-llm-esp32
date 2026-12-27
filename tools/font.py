"""tools/font.txt -> src/font.h: шрифт экрана, 12 точек в высоту.
Строка: символ, с какого ряда начинается, ряды сверху вниз (*N - повторить). "= а a" - латинская такая же, как русская."""
from pathlib import Path
root = Path(__file__).parent.parent
g = {" ": [0, 0, 0]}
for line in (root / "tools/font.txt").read_text().splitlines():
    c, top, *rows = line.split()
    if c == "=" and not top.isdigit(): g[rows[0]] = g[top]; continue
    rows = [r.split("*")[0] for r in rows for _ in range(int((r.split("*") + [1])[1]))]
    y, w = int(top), len(rows[0])
    assert y + len(rows) <= 12 and w <= 8 and all(len(r) == w and set(r) <= {".", "#"} for r in rows), c
    g[c] = [sum(1 << y + i for i, r in enumerate(rows) if r[x] == "#") for x in range(w)]
out = ["// Собрано tools/font.py из tools/font.txt", "#pragma once", "#include <stdint.h>", "",
       "struct Glyph { uint16_t code; uint8_t w; uint16_t col[8]; };  // бит 0 - верхний ряд", "static const Glyph FONT[] = {"]
out += [f"    {{0x{ord(c):03x}, {len(v)}, {{{', '.join(map(str, v))}}}}}," for c, v in sorted(g.items())] + ["};", ""]
(root / "src/font.h").write_text("\n".join(out))
print(len(g), "символов")
