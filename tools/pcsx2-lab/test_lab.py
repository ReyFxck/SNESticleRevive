#!/usr/bin/env python3
"""Fast host checks for the fixture and diagnostics parser, no PCSX2/BIOS."""
from pathlib import Path
import struct
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import pcsx2_lab as lab
import make_audio_rom as fixture

class LabTests(unittest.TestCase):
    def test_rom(self):
        rom = fixture.make_rom()
        self.assertEqual(len(rom), 32768)
        self.assertEqual(rom, fixture.make_rom())
        self.assertEqual(rom[0x7fc0:0x7fd5], fixture.TITLE)
        self.assertEqual(struct.unpack_from("<H", rom, 0x7ffc)[0], 0x8000)
        complement, checksum = struct.unpack_from("<HH", rom, 0x7fdc)
        self.assertEqual(complement ^ checksum, 0xffff)
        self.assertEqual(sum(rom) & 0xffff, checksum)
        spc = fixture.spc_program()
        self.assertEqual(struct.unpack_from("<HH", spc), (fixture.SAMPLE, fixture.SAMPLE))
        self.assertLess(len(spc), 255)
        self.assertEqual(spc[fixture.SAMPLE-fixture.DIR+9] & 7, 7)
        table = spc[fixture.SPC_ENTRY-fixture.DIR+23:]
        self.assertEqual(dict(zip(table[::2],table[1::2]))[0x4c], 0xff)
        self.assertEqual(dict(zip(table[::2],table[1::2]))[0x4d], 0xff)
        self.assertTrue(all(dict(zip(table[::2],table[1::2]))[15+(i<<4)] for i in range(8)))

    def test_colors(self):
        self.assertEqual(lab.dominant(bytes([0,180,0])*640), "green")
        self.assertEqual(lab.dominant(bytes([0,0,180])*640), "blue")
        self.assertEqual(lab.dominant(bytes([180,0,0])*640), "red")
        self.assertIsNone(lab.dominant(bytes([0,0,0])*640))
        self.assertIsNone(lab.dominant(bytes([255,255,255])*640))
        self.assertIsNone(lab.dominant(bytes([0,180,0,0,0,180])*320))

    def test_parser(self):
        p = lab.parse_log("""
[    4.0000] MainLoopInit OK
[    5.0000] [rom] file='audio-lab.sfc' bytes=32768 crc32=1234ABCD title='REVIVE AUDIO LAB' mapper='LoROM'
[    7.0000] [snes-frame] f=120 rom-video=ntsc host-target=60 budget=4915200 cycles min/avg/max=3000000/3678340/3800000 slow=0 threshold=105% capacity=80.1 fps
[    7.0000] [snes-perf] diag=general f=120 avg=3678340 capacity=80.1 fps peak=101% cpu=60% ppu=16% sa1=0% gsu=0% apu=2% mix=16% mdma=0% hdma=0%
[    7.0000] [ps2-frame] session=1 input=120 host-hz=60 display-frames=120 count avg loop/prep/submit/flip=4915200/200/300/2949120 work min/avg/max=100/1966080/2100000
[    7.0001] [ps2-audio] session=1 ee/io=8/1024 underruns=3 silent=512 backpressure=1 missed-refills=2
[    7.0002] [ps2-audio-queue] capacity/min/max=4096/24/2000
[    7.0003] [ps2-audio-rpc] session=1 submitted/accepted=4000/3900 zero/partial=1/2 stats/service=3/4 flight/pending=100/1 rebuffer/count-active=3/0
[    7.0004] [ps2-cadence] session=1 host-hz=60 intervals=120 avg/max/tail=4915200/5300000/100 over105/150=1/0
[    8.0000] [ps2-frame] incomplete line
""")
        self.assertTrue(p["boot"])
        self.assertEqual(p["rom"][0]["crc32"], "1234ABCD")
        self.assertEqual(len(p["frames"]), 1)
        self.assertEqual(p["core"][0]["frame"], 120)
        self.assertAlmostEqual(p["core"][0]["core_ms"], 12.472669813)
        self.assertEqual(p["perf"][0]["mix"], 16)
        self.assertAlmostEqual(p["frames"][0]["guest_work_ms"], 1000/150)
        self.assertEqual(p["audio"][0]["underruns"], 3)
        self.assertEqual(p["audio"][0]["silent"], 512)
        self.assertEqual(p["queue"][0]["capacity"], 4096)
        self.assertEqual(p["rpc"][0]["accepted"], 3900)
        self.assertEqual(p["cadence"][0]["guest_display_fps"], 60)
        self.assertFalse(lab.parse_log("")["boot"])

if __name__ == "__main__":
    unittest.main()
