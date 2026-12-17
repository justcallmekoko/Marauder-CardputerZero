#!/usr/bin/env python3
"""Regenerate the bundled one-bit Marauder handheld font at UI sizes 8-24."""

from pathlib import Path
import os
import subprocess


ROOT = Path(__file__).resolve().parents[1]
SOURCE = Path("assets/fonts/Marauder-Handheld.ttf")
OUTPUT = Path("src/app/fonts")
CONVERTER = "lv_font_conv@1.5.3"
NOTICE = """/*
 * Bitmap glyphs derived from Marauder-Handheld.ttf (Adafruit GFX 5x7).
 * Copyright (c) 2012 Adafruit Industries. All rights reserved.
 * See assets/fonts/Marauder-Handheld-LICENSE.txt for the BSD terms.
 * Generated with tools/generate_handheld_fonts.py; do not edit by hand.
 */
"""


def main():
    (ROOT / OUTPUT).mkdir(parents=True, exist_ok=True)
    command = "npx.cmd" if os.name == "nt" else "npx"
    for size in range(8, 25):
        name = f"marauder_handheld_{size}"
        target = OUTPUT / f"{name}.c"
        subprocess.run(
            [command, "--yes", CONVERTER, "--font", str(SOURCE), "-r", "0x20-0x7E",
             "--size", str(size), "--bpp", "1", "--format", "lvgl", "--no-compress",
             "--lv-include", "lvgl.h", "--lv-font-name", name, "-o", str(target)],
            cwd=ROOT, check=True,
        )
        path = ROOT / target
        generated = path.read_text(encoding="utf-8").rstrip() + "\n"
        with path.open("w", encoding="utf-8", newline="\n") as stream:
            stream.write(NOTICE + generated)


if __name__ == "__main__":
    main()
