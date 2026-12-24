"""web/index.html -> src/page.h (gzip). Запускается PlatformIO перед сборкой."""
import gzip
from pathlib import Path
try:
    Import("env")  # noqa: F821
    root = Path(env["PROJECT_DIR"])  # noqa: F821
except NameError:
    root = Path(__file__).parent.parent
z = gzip.compress((root / "web/index.html").read_bytes(), 9, mtime=0)
text = "#pragma once\n#include <stdint.h>\nstatic const uint8_t PAGE[] = {" + ",".join(map(str, z)) + "};\n"
out = root / "src/page.h"
if not out.exists() or out.read_text() != text:
    out.write_text(text)
print(f"страница: {len(z)} байт")
