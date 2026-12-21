#!/usr/bin/env python3
"""Optional native-rate envelope A/B with system libgme (no game files).
Run from any directory: python3 tools/pputest/test_sdsp_reference.py
Requires gcc/g++ (or CC/CXX) and libgme.so.0. Not a full PCM equality test:
different KON latency, output gain and pipeline details remain in Revive.
"""
import ctypes as C
import ctypes.util
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

def spc_fixture(attack):
    image = bytearray(0x10200)
    image[:33] = b"SNES-SPC700 Sound File Data v0.30"
    image[0x21:0x25] = bytes([0x1a, 0x1a, 0x1a, 30])
    struct.pack_into("<H", image, 0x25, 0x240)
    image[0x2b] = 0xef
    aram = memoryview(image)[0x100:0x10100]
    struct.pack_into("<HH", aram, 0x200, 0x210, 0x210)
    aram[0x210:0x219] = bytes([0xa3, 0x77, 0x77, 0x77, 0x77,
                              0x99, 0x99, 0x99, 0x99])
    code = bytearray()
    for reg, val in [(0x6c,0x20),(0x0c,127),(0x1c,127),(0x5d,2),
                     (0,127),(1,127),(2,0),(3,0x10),(4,0),
                     (5,0x80|attack),(6,0xe0),(0x4c,1)]:
        code.extend([0x8f,reg,0xf2,0x8f,val,0xf3]) # MOV dp,#immediate
    code.extend([0x2f,0xfe]) # idle loop
    aram[0x240:0x240+len(code)] = code
    image[0x10100+0x6c] = 0xe0
    return bytes(image)

def libgme_reference():
    name = ctypes.util.find_library("gme")
    if not name:
        raise SystemExit("Install the system libgme runtime to run this optional comparison.")
    g = C.CDLL(name)
    g.gme_open_data.argtypes = [C.c_void_p,C.c_long,C.POINTER(C.c_void_p),C.c_int]
    g.gme_open_data.restype = C.c_char_p
    g.gme_start_track.argtypes = [C.c_void_p,C.c_int]
    g.gme_start_track.restype = C.c_char_p
    g.gme_play.argtypes = [C.c_void_p,C.c_int,C.c_void_p]
    g.gme_play.restype = C.c_char_p
    g.gme_ignore_silence.argtypes = [C.c_void_p,C.c_int]
    g.gme_delete.argtypes = [C.c_void_p]
    def render(attack):
        data = spc_fixture(attack)
        emu = C.c_void_p()
        error = g.gme_open_data(data,len(data),C.byref(emu),32000)
        if error:
            raise RuntimeError(error.decode())
        try:
            g.gme_ignore_silence(emu,1)
            error = g.gme_start_track(emu,0)
            if error: raise RuntimeError(error.decode())
            pcm = (C.c_int16 * 8192)()
            error = g.gme_play(emu,len(pcm),pcm)
            if error: raise RuntimeError(error.decode())
            return pcm[::2]
        finally:
            g.gme_delete(emu)
    return render

def rise(samples):
    """First >90% of the next 1024 samples' peak, relative to audible onset."""
    first = next(i for i,x in enumerate(samples) if abs(x)>20)
    window = samples[first:first+1024]
    peak = max(map(abs,window))
    return next(i for i,x in enumerate(window) if abs(x)>0.9*peak)

def main():
    reference = libgme_reference()
    flags = ["-O2","-fno-strict-aliasing","-fwrapv","-ffunction-sections",
             "-fdata-sections","-DCODE_PLATFORM=1","-DCODE_DEBUG=0",
             "-DCODE_PROFILE=0","-DSNDBG_LOG=0"]
    for p in ("src/common/base","src/common/render","src/common/debug",
              "src/snes/apu","src/snes/core","src/snes/cpu"):
        flags += ["-I", p]
    with tempfile.TemporaryDirectory() as tmp:
        brr = str(Path(tmp)/"brr.o")
        exe = str(Path(tmp)/"envelope")
        subprocess.run([os.environ.get("CC","cc"),*flags,"-c",
                        "src/snes/apu/snspcbrr.c","-o",brr],cwd=ROOT,check=True)
        subprocess.run([os.environ.get("CXX","c++"),*flags,"-Wl,--gc-sections",
                        "tools/pputest/sdsp_envelope_pcm.cpp",
                        "src/snes/apu/snspcmix.cpp","src/snes/apu/snspcdsp.cpp",
                        "src/common/render/mixbuffer.cpp",brr,"-o",exe],
                       cwd=ROOT,check=True)
        for attack,tolerance in [(15,4),(14,8),(13,8)]:
            result=subprocess.check_output([exe,str(attack)])
            assert len(result)==4096*4
            pcm=struct.unpack("<8192h",result)[::2]
            got,want=rise(pcm),rise(reference(attack))
            print(f"attack={attack}: Revive={got}, libgme={want} frames to 90% of peak")
            assert abs(got-want)<=tolerance, "attack rise differs from independent reference"
    print("Independent S-DSP envelope onset comparison: PASS")

if __name__ == "__main__":
    main()
