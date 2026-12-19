"""src/switch/logo_png.h from assets/: the logo's pictures, built into the app.

    python tools/embed_logo.py           (regenerate it)
    python tools/embed_logo.py --check   (verify it matches assets/)

The pictures are assets/logo.svg and assets/logo-mark.svg, rendered at the size
they are drawn at, so that they stay sharp.
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "src" / "switch" / "logo_png.h"
PICTURES = {"kLogoPng": "logo-220.png", "kLogoMarkPng": "logo-mark-44.png"}


def build():
    lines = ["// Made by tools/embed_logo.py from assets/: not to be edited.",
             "#pragma once", "", "namespace gnx {"]
    for name, leaf in PICTURES.items():
        data = (ROOT / "assets" / leaf).read_bytes()
        lines += ["", f"inline constexpr unsigned char {name}[] = {{"]
        lines += ["    " + ",".join(map(str, data[i:i + 24])) + ","
                  for i in range(0, len(data), 24)]
        lines.append("};")
    return "\n".join(lines + ["", "}  // namespace gnx"]) + "\n"


if __name__ == "__main__":
    if "--check" in sys.argv:
        if not OUT.exists() or OUT.read_text("utf-8") != build():
            sys.exit("logo_png.h is out of date: run tools/embed_logo.py")
    else:
        OUT.write_text(build(), "utf-8")
