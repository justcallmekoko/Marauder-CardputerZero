#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
import hashlib
import json
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
DIRECTORY = ROOT / "screenshot/find-my-sound-ui"
manifest = json.loads((DIRECTORY / "manifest.json").read_text())
assert manifest["viewport"] == [320, 170]
assert manifest["render_kind"] == "actual-lvgl-snapshot"
entries = manifest["screenshots"]
assert {item["theme"] for item in entries} == {"light", "dark"}
assert {item["view"] for item in entries} == {
    "service-progress", "completed", "command-failure", "uncertain",
    "cleanup-warning",
}
assert len({item["file"] for item in entries}) == len(entries)

for item in entries:
    data = (DIRECTORY / item["file"]).read_bytes()
    assert hashlib.sha256(data).hexdigest() == item["sha256"], item["file"]
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    width, height, depth, color_type = struct.unpack(">IIBB", data[16:26])
    assert (width, height, depth) == (320, 170, 8), item["file"]
    assert color_type in (2, 6), item["file"]  # RGB or RGBA
    offset, compressed = 8, bytearray()
    while offset < len(data):
        length = struct.unpack(">I", data[offset:offset + 4])[0]
        kind = data[offset + 4:offset + 8]
        payload = data[offset + 8:offset + 8 + length]
        if kind == b"IDAT":
            compressed.extend(payload)
        offset += 12 + length
    pixels = zlib.decompress(compressed)
    channels = 3 if color_type == 2 else 4
    assert len(pixels) == height * (1 + width * channels), item["file"]
    assert len(set(pixels)) >= 24, item["file"]  # Reject blank/near-blank frames.

print("Find My Sound screenshot metadata/content checks passed")
