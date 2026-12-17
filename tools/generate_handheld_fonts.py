#!/usr/bin/env python3
"""Regenerate the bundled one-bit Marauder handheld font at UI sizes 8-24."""

from pathlib import Path
import os
import re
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


def close_vertical_stroke_gaps(source: str) -> str:
    """Bridge single blank pixels between parts of the same vertical stroke.

    The source TTF keeps tiny spaces between its original 5x7 pixels. At larger
    raster sizes those spaces become visible horizontal cuts in the letters.
    Work on the generated 1-bit glyphs so the fix is deterministic and leaves
    all font metrics and intentional multi-pixel openings unchanged.
    """
    bitmap = re.search(
        r"(static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap\[\] = \{\n)(.*?)(\n\};)",
        source, re.DOTALL,
    )
    descriptors = re.search(r"static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\] = \{(.*?)\n\};", source, re.DOTALL)
    if bitmap is None or descriptors is None:
        raise ValueError("lv_font_conv bitmap or descriptors not found")

    dimensions = [
        (int(width), int(height))
        for width, height in re.findall(r"\.box_w = (\d+), \.box_h = (\d+)", descriptors.group(1))
    ][1:]  # Glyph ID zero is reserved.
    chunks = re.findall(r"(    /\* U\+[0-9A-F]{4} .*?\*/\n)(.*?)(?=\n    /\* U\+|\Z)", bitmap.group(2), re.DOTALL)
    if len(chunks) != 95 or len(dimensions) != len(chunks):
        raise ValueError("unexpected printable ASCII glyph count")

    repaired = []
    for glyph_index, ((comment, data), (width, height)) in enumerate(zip(chunks, dimensions)):
        values = [int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]+)", data)]
        bit_count = width * height
        if len(values) != max(1, (bit_count + 7) // 8):
            raise ValueError(f"unexpected bitmap length for {comment.strip()}")
        bits = [(values[index // 8] >> (7 - index % 8)) & 1 for index in range(bit_count)]
        fixed = bits.copy()
        for y in range(1, height - 1):
            for x in range(width):
                index = y * width + x
                if not bits[index] and bits[index - width] and bits[index + width]:
                    fixed[index] = 1
        packed = [0] * len(values)
        for index, bit in enumerate(fixed):
            packed[index // 8] |= bit << (7 - index % 8)
        rows = ["    " + ", ".join(f"0x{value:x}" for value in packed[start:start + 8]) + ","
                for start in range(0, len(packed), 8)]
        if glyph_index == len(chunks) - 1:
            rows[-1] = rows[-1].rstrip(",")
        repaired.append(comment + "\n".join(rows))

    return source[:bitmap.start(2)] + "\n\n".join(repaired) + source[bitmap.end(2):]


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
        generated = close_vertical_stroke_gaps(path.read_text(encoding="utf-8")).rstrip() + "\n"
        with path.open("w", encoding="utf-8", newline="\n") as stream:
            stream.write(NOTICE + generated)


if __name__ == "__main__":
    main()
