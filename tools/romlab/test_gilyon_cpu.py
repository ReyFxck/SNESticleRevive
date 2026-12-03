#!/usr/bin/env python3
"""Run pinned Gilyon 65C816 test ROM v1.4 against portable ROM Lab.

Build: bash tools/romlab/build.sh
Run:   python3 tools/romlab/test_gilyon_cpu.py
Offline: add --rom-dir DIR containing verified *-checksummed.sfc files.
"""
import argparse
import hashlib
import io
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
ARCHIVE_URL = "https://github.com/gilyon/snes-tests/releases/download/v1.4/snes-tests.zip"
ARCHIVE_SHA256 = "c3a39e15a9f3789fe143e54dfa035c988204576eafacf97df8ff3546a917c5e9"
VARIANTS = {
    "basic": ("d479bde706b9e16d76c0dfe98e2b2d3f5348f9dcb911e6a36b898f4201fc98bb",
              "793a4425569649314b200d6bcdc21ea8e69684f9b99ad0a41ba6a4a526d28c3b", 0x452),
    "full": ("f61de78d346a68c166d67472a414e5d207368889d37b977d1338f9221ca6400e",
             "b5d0559118df83c1138550d46154eaa0a810013b4adaaa2ce52374759dca6e98", 0x649),
}

# Read the project's actual host ABI, not guessed offsets in a state dump.
READER = r'''
#include <cstdio>
#include <cstring>
#include "types.h"
#include "snes.h"
#include "snstate.h"
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    static SnesStateT state;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    bool valid = fread(&state, 1, sizeof state, f) == sizeof state
                 && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!valid || memcmp(state.Tag, "SNS", 4)) return 2;
    unsigned id = state.Ram[0x10] | (unsigned(state.Ram[0x11]) << 8);
    char status[17] = {};
    for (unsigned i = 0; i < 16; ++i)
        status[i] = char(state.PPU.m_VRAM[0x32 + i] & 0xff);
    printf("%04X %s\n", id, status);
    return 0;
}
'''


def verify(payload, expected, label):
    if hashlib.sha256(payload).hexdigest() != expected:
        raise SystemExit(f"{label}: SHA-256 mismatch")


def prepare(archive, variant, destination):
    original, prepared, _ = VARIANTS[variant]
    image = bytearray(archive.read(f"cputest/cputest-{variant}.sfc"))
    verify(image, original, variant)
    offset = 0x7fdc
    if len(image) != 256 * 1024 or image[offset:offset+4] != b"\x00\x00\xff\xff":
        raise SystemExit(f"{variant}: unexpected LoROM checksum placeholder")
    checksum = sum(image) & 0xffff
    image[offset:offset+4] = (checksum ^ 0xffff).to_bytes(2, "little") + checksum.to_bytes(2, "little")
    verify(image, prepared, variant + " normalized")
    destination.write_bytes(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom-dir", type=Path, help="use already prepared ROMs without network")
    parser.add_argument("--romlab", type=Path, default=ROOT / "tools/romlab/romlab")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="snesticle-gilyon-") as temp:
        work = Path(temp)
        archive = None
        if args.rom_dir is None:
            with urlopen(ARCHIVE_URL, timeout=60) as response:
                data = response.read()
            verify(data, ARCHIVE_SHA256, "release archive")
            archive = ZipFile(io.BytesIO(data))
        reader = work / "read-state"
        cpp = work / "read-state.cpp"
        cpp.write_text(READER)
        includes = ["src", "src/app", "src/common/base", "src/common/debug", "src/common/io",
                    "src/common/render", "src/snes", "src/snes/apu", "src/snes/core",
                    "src/snes/cpu", "src/snes/ppu", "src/snes/rom", "src/snes/state"]
        subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=gnu++17",
                        "-DCODE_PLATFORM=1", "-DCODE_DEBUG=0", "-DCODE_PROFILE=0",
                        "-DSNDBG_LOG=0", "-DSNESTICLE_ROMLAB=1",
                        *["-I" + str(ROOT / d) for d in includes],
                        str(cpp), "-o", str(reader)], check=True)
        failed = False
        for variant, (_, prepared, last_id) in VARIANTS.items():
            filename = f"cputest-{variant}-checksummed.sfc"
            if archive is None:
                rom = args.rom_dir.resolve() / filename
                verify(rom.read_bytes(), prepared, variant)
            else:
                rom = work / filename
                prepare(archive, variant, rom)
            dumps = work / variant
            subprocess.run([str(args.romlab.resolve()), "run", "--rom", str(rom),
                            "--frames", "600", "--verify-determinism",
                            "--dump-dir", str(dumps)], check=True)
            states = list(dumps.glob("final-*.state"))
            if len(states) != 1:
                raise SystemExit(f"{variant}: expected one final state")
            result = subprocess.check_output([str(reader), str(states[0])], text=True).strip()
            test_id, _, status = result.partition(" ")
            ok = int(test_id, 16) == last_id and status.rstrip() == "Success"
            print(f"Gilyon {variant}: test ${test_id}, {status or 'no status'}; "
                  f"{last_id + 1}/{last_id + 1} PASS" if ok else
                  f"Gilyon {variant}: test ${test_id}, {status or 'no status'}; FAIL", flush=True)
            failed |= not ok
        if archive is not None:
            archive.close()
        return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
