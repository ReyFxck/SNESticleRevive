#!/usr/bin/env python3
"""Pack the two credits PNGs into the existing GS-native IIF1 texture.

Requires ImageMagick 7 (magick). No image decoder or new VRAM at runtime.
Run from any directory; --check compares the committed pixels with a rebuild.
"""
import argparse
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
ATLAS = ROOT / "src/platform/ps2/ui/assets/ui_icons.iif"
ART = ROOT / "assets/credits"
WIDTH, HEIGHT = 256, 128
HEADER = struct.pack("<4sIII", b"IIF1", WIDTH, HEIGHT, 0)

# One-pixel separation from the original SNESticle artwork (y=34..90).
# The top rectangle previously contained the small square Mesen icon.
REGIONS = (
    ("mesen.png", 144, 1, 100, 32, False),
    ("eclipse.png", 2, 93, 77, 34, True),
)


def pixels(name, w, h, trim):
    cmd = ["magick", str(ART / name)]
    if trim:
        # The official source has broad blank black side margins.
        cmd += ["-fuzz", "1%", "-trim", "+repage"]
    cmd += ["-filter", "Lanczos", "-resize", f"{w}x{h}!",
            "-depth", "8", "RGBA:-"]
    raw = bytearray(subprocess.check_output(cmd))
    assert len(raw) == w * h * 4
    # GS PSMCT32 uses alpha 0x80 for fully opaque (not 0xFF).
    for i in range(3, len(raw), 4):
        raw[i] = (raw[i] * 128 + 127) // 255
    return raw


def build(source):
    assert source[:16] == HEADER and len(source) == 16 + WIDTH * HEIGHT * 4
    out = bytearray(source)
    # Clear the old icon and a one-pixel linear-filter guard. The remaining
    # controller cells and SNESticle logo must never change.
    def clear(x, y, w, h):
        for row in range(y, y+h):
            first = 16 + 4*(row*WIDTH+x)
            out[first:first+w*4] = bytes(w*4)
    clear(143, 0, 102, 34)
    clear(1, 92, 79, 36)
    for name, x, y, w, h, trim in REGIONS:
        raw = pixels(name, w, h, trim)
        for row in range(h):
            first = 16 + 4*((y+row)*WIDTH+x)
            out[first:first+w*4] = raw[row*w*4:(row+1)*w*4]
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    original = ATLAS.read_bytes()
    result = build(original)
    if args.check:
        if result != original:
            raise SystemExit("credits atlas is not synchronized with the source PNGs")
        print("Credits atlas: exact offline rebuild PASS")
    else:
        ATLAS.write_bytes(result)
