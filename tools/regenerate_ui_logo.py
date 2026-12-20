#!/usr/bin/env python3
"""Refresh the embedded IIF1 logo from the project's original PNG.

The controller icons remain byte-for-byte unchanged. Requires Pillow;
the target PS2 needs neither Pillow nor a PNG decoder for this image.
"""
import struct
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
atlas_path = ROOT / "src/platform/ps2/ui/assets/ui_icons.iif"
raw = atlas_path.read_bytes()
magic, width, height, fmt = struct.unpack("<4sIII", raw[:16])
if magic != b"IIF1" or fmt != 0 or (width, height) not in ((128, 64), (256, 128)):
    raise ValueError("unexpected IIF1 atlas")
old = Image.frombytes("RGBA", (width, height), raw[16:])
atlas = Image.new("RGBA", (256, 128))
atlas.paste(old.crop((0, 0, 128, 32)), (0, 0))

logo = Image.open(ROOT / "docs/controls/SNESTICLE.png").convert("RGBA")
logo = logo.crop(logo.getbbox()).resize((252, 57), Image.Resampling.LANCZOS)
# GS alpha uses 0..128 rather than PNG's 0..255.
logo.putalpha(logo.getchannel("A").point(lambda a: (a + 1) // 2))
atlas.paste(logo, (2, 34))
atlas_path.write_bytes(struct.pack("<4sIII", b"IIF1", 256, 128, 0) + atlas.tobytes())
