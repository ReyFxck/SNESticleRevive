#!/usr/bin/env python3
"""Fast host checks for the fixture and diagnostics parser, no PCSX2/BIOS."""
from pathlib import Path
import struct
import sys
import unittest
import tempfile
import copy

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import pcsx2_lab as lab
import make_audio_rom as fixture
import compare as ab
import compare_gsu_windows as gsu_ab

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

    def test_pcm_capture_config(self):
        import configparser
        config = configparser.ConfigParser()
        config.read_string(lab.configure_pcm_capture((HERE/"PCSX2.ini").read_text()))
        self.assertEqual(config["SPU2/Output"]["Backend"], "SDL")
        self.assertEqual(config["SPU2/Output"]["SyncMode"], "Disabled")
        self.assertEqual(config["SPU2/Output"].getint("BufferMS"), 150)

    def test_spu2_refill_telemetry(self):
        result = lab.parse_log(
            "[  1.0000] [snes-frame] f=120 rom-video=ntsc host-target=60 budget=4915200 cycles min/avg/max=1/2/3 slow=0 threshold=105% capacity=60.0 fps\n"
            "[  1.0001] [ps2-audio-spu2] refills=187 started/paused=1/0\n")
        self.assertEqual(result["audio_spu2"], [{
            "refills": 187, "started": 1, "paused": 0, "frame": 120,
            "wall_timestamp": 1.0001}])
        self.assertEqual(lab.parse_log("")["audio_spu2"], [])

    def test_colors(self):
        self.assertEqual(lab.dominant(bytes([0,180,0])*640), "green")
        self.assertEqual(lab.dominant(bytes([0,0,180])*640), "blue")
        self.assertEqual(lab.dominant(bytes([180,0,0])*640), "red")
        self.assertIsNone(lab.dominant(bytes([0,0,0])*640))
        self.assertIsNone(lab.dominant(bytes([255,255,255])*640))
        self.assertIsNone(lab.dominant(bytes([0,180,0,0,0,180])*320))

    def test_events(self):
        ev = lab.parse_events(["0:Return", "2:k:0.2", "4:Down"], 6)
        self.assertEqual(ev[0], {"at": 0.0, "key": "Return", "hold": .12})
        self.assertEqual(ev[1]["hold"], .2)
        for bad in (["nan:k"], ["0:Escape"], ["4:k:3"], ["2:k", "2.1:l"], ["1:k:inf"], ["2"], ["2:k", "1:l"]):
            with self.assertRaises(ValueError):
                lab.parse_events(bad, 6)

    def test_rom_identity(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "workload.smc"
            rom = fixture.make_rom()
            path.write_bytes(rom)
            expected = lab.linear_rom_identity(path)
            path.write_bytes(bytes(512) + rom)
            self.assertEqual(lab.linear_rom_identity(path), expected)
            self.assertEqual(expected[1], len(rom))

    def test_checkpoint(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            template = root / "template"
            name = "host_000-workload.s1a"
            directory = template / "SNESticle/SNES"
            (directory / "_pcsx2_meta").mkdir(parents=True)
            (template / "_pcsx2_superblock").write_bytes(bytes(8192))
            meta = bytearray(512)
            meta[64:85] = b"host:000-workload.s1a"
            (directory / "_pcsx2_meta" / name).write_bytes(meta)
            (directory / name).write_bytes(b"old save")
            state = root / "checkpoint.state"
            payload = b"synthetic payload"
            header = b"SNRSTATE" + struct.pack("<14I", 1, 64, len(payload),
                0, 1234, 32768, 0, 0, 1, 0, 0, 0, 0, 0)
            state.write_bytes(header + payload)
            card = root / "card"
            lab.inject_checkpoint(card, template, state, 1234, 32768)
            self.assertEqual((card / "SNESticle/SNES" / name).read_bytes(), header + payload)
            new_meta = (card / "SNESticle/SNES/_pcsx2_meta" / name).read_bytes()
            self.assertEqual(struct.unpack_from("<I", new_meta, 4)[0], len(header + payload))
            self.assertEqual(new_meta[64:85], b"host:000-workload.s1a")
            self.assertEqual((directory / name).read_bytes(), b"old save")
            with self.assertRaisesRegex(ValueError, "different ROM"):
                lab.inject_checkpoint(root / "wrong", template, state, 5678, 32768)
            state.write_bytes(header)
            with self.assertRaisesRegex(ValueError, "payload size"):
                lab.inject_checkpoint(root / "short", template, state, 1234, 32768)

    def test_hostfs_checkpoint(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            state = root / "source.state"
            payload = b"fixture"
            header = b"SNRSTATE" + struct.pack("<14I", 1, 64, len(payload),
                0, 1234, 32768, 0, 0, 1, 0, 0, 0, 0, 0)
            state.write_bytes(header + payload)
            guest = root / "guest"
            lab.inject_hostfs_checkpoint(guest, state, 1234, 32768)
            self.assertEqual((guest / "SNESticle/SNES/000-workload.s1a").read_bytes(), header + payload)
            self.assertEqual((guest / "SNESticle/state.cfg").read_bytes(),
                             b"SNRSCFG1" + struct.pack("<6I", 2, 32, 5, 0, 0, 0))
            self.assertEqual(state.read_bytes(), header + payload)
            with self.assertRaisesRegex(ValueError, "different ROM"):
                lab.inject_hostfs_checkpoint(root / "wrong", state, 5678, 32768)
            bad = bytearray(header)
            struct.pack_into("<I", bad, 36, 1)
            state.write_bytes(bad + payload)
            with self.assertRaisesRegex(ValueError, "slot 1"):
                lab.inject_hostfs_checkpoint(root / "wrong-slot", state, 1234, 32768)

    def test_gsu_source_windows(self):
        def window(end, core, retired=3000):
            return (f"[snes-core-state] cpu pc/p/e/signal=008001/34/0/00 spc pc/psw=FFCF/00\n"
                    f"[snes-gsu-motion] dir=0 frames=120 slow=0 max=1 core={core} gsu=294912 ppu=0 retired={retired} outside=0 fills=0 source-end={end}\n"
                    f"[snes-gsu-motion] dir=1 frames=0 slow=0 max=0 core=0 gsu=0 ppu=0 retired=0 outside=0 fills=0 source-end={end}\n")
        prefix = "[snes-gsu-checkpoint] loaded-frame=7500\n"
        a = window(120, 100) + prefix + window(7620, 35389440) + window(7740, 35389440)
        b = prefix + window(7620, 17694720) + window(7740, 17694720)
        result = gsu_ab.compare(a, b)
        self.assertEqual(result["first"], 7501)
        self.assertEqual(result["end"], 7740)
        self.assertEqual(result["checkpoints"], 2)
        self.assertEqual(result["reference"]["core_ms"], 1)
        self.assertEqual(result["candidate"]["core_ms"], .5)
        self.assertIsNone(result["candidate"]["jit"])
        self.assertAlmostEqual(result["reference"]["gsu_budget_60hz_ms"], 1000/60-1+1/120)
        jit = ("[snes-gsu-jit] enabled=1 runs=10 retired=750 compiled=2\n"
               "[snes-gsu-jit-cost] probes=30 samples/hits=0/0\n")
        with_jit = prefix + window(7620, 17694720) + jit + window(7740, 17694720) + jit
        result = gsu_ab.compare(a, with_jit)
        self.assertEqual(result["candidate"]["jit"]["coverage_pct"], 25)
        self.assertEqual(result["candidate"]["jit"]["probes"], 60)
        self.assertEqual(result["candidate"]["jit"]["compiled"], 4)
        self.assertEqual(gsu_ab.compare(a, with_jit, skip=1)["candidate"]["jit"]["retired"], 750)
        with self.assertRaisesRegex(ValueError, "invalid native JIT"):
            gsu_ab.compare(a, with_jit.replace("retired=750 compiled", "retired=3001 compiled"))
        with self.assertRaisesRegex(ValueError, "mismatched native workload"):
            gsu_ab.compare(a, prefix + window(7620, 100, retired=4000))
        with self.assertRaisesRegex(ValueError, "no successful"):
            gsu_ab.compare(a, window(7620, 100))
        with self.assertRaisesRegex(ValueError, "different saved source"):
            gsu_ab.compare(a, b.replace("loaded-frame=7500", "loaded-frame=7499"))

    def test_compare(self):
        a = {"variant":"diag1", "rom_sha256":"private", "workload":"external", "status":"observed-frame-progress",
             "core":[{"frame":f,"core_ms":10,"video":"ntsc","budget":1,"host_target":60} for f in (120,240,360,480)],
             "core_states":[{"frame":f,"cpu_pc":"008000","wall_timestamp":1} for f in (120,240,360)],
             "cpu_split":[{"frame":240,"cpu_ms":6,"cpu_no_sync_ms":5}],
             "wram_poll":[{"frame":240,"iterations":3}],
             "gs_pixels":[{"frame":240,"mismatch":0,"samples":10}],
             "video_counts":[{"frame":240,"skipped":0}],
             "audio":[{"frame":240,"underruns":2}]}
        b=copy.deepcopy(a)
        b["core"][1]["core_ms"]=9
        b["cpu_split"][0]["cpu_no_sync_ms"]=4
        b["vblank_poll"]=[{"frame":240,"iterations":100}]
        b["core_states"][1]["wall_timestamp"]=2
        b["core_states"][2]["cpu_pc"]="008001"
        result=ab.compare(a,b)
        self.assertEqual(result["common_frames"],[240,360,480])
        self.assertEqual(result["sampled_state_match_frames"],[240])
        self.assertEqual(result["sampled_state_differ_frames"],[360])
        self.assertEqual(result["sampled_state_unavailable_frames"],[480])
        self.assertEqual(result["metrics_state_matched"]["core_ms"]["delta_pct"],-10)
        self.assertIsNone(result["metrics_common"]["copy_cycles"])
        self.assertEqual(result["metrics_state_matched"]["cpu_no_sync_ms"]["delta_pct"],-20)
        self.assertIsNone(result["poll_iterations"]["vblank_poll"]["baseline"])
        self.assertEqual(result["poll_iterations"]["vblank_poll"]["candidate"]["iterations"],100)
        self.assertEqual(result["samples"]["candidate"],10)
        self.assertEqual(result["audio_end"]["frame"],240)
        self.assertNotIn("private",str(result))
        b["rom_sha256"]="different"
        with self.assertRaises(ValueError): ab.compare(a,b)

    def test_parser(self):
        p = lab.parse_log("""
[    4.0000] MainLoopInit OK
[    5.0000] [rom] file='audio-lab.sfc' bytes=32768 crc32=1234ABCD title='REVIVE AUDIO LAB' mapper='LoROM'
[    6.9990] [snes-gs] frames/lines=120/26880 avgcyc sync/copy/kick=16/7311/6 avg-copy-bytes=1024
[    6.9990] [snes-gs-pixels] samples/mismatch/backdrop/backdrop-blue/blue=6720/0/9/1/2 lut-repairs=0
[    7.0000] [snes-frame] f=120 rom-video=ntsc host-target=60 budget=4915200 cycles min/avg/max=3000000/3678340/3800000 slow=0 threshold=105% capacity=80.1 fps
[    7.0000] [snes-perf] diag=general f=120 avg=3678340 capacity=80.1 fps peak=101% cpu=60% ppu=16% sa1=0% gsu=0% apu=2% mix=16% mdma=0% hdma=0%
[    7.0000] [snes-perf-split] f=120 avg-cpu/sync/no-sync=2000000/100000/1900000 avg-hdma/sync/no-sync=10000/100/9900 cgram-fast/total=0/0
[    7.0000] [snes-cpu-wram-poll] iterations=15000
[    7.0000] [snes-cpu-vblank-poll] iterations=25000
[    7.0000] [snes-cpu-spans] move-bytes=8000 apu-reads=2000
[    7.0000] [snes-cpu-apu] f=120 avg-nested-spc=400000 avg-no-ppu-spc=1500000
[    7.0000] [ps2-frame] session=1 input=120 host-hz=60 display-frames=120 count avg loop/prep/submit/flip=4915200/200/300/2949120 work min/avg/max=100/1966080/2100000
[    7.0001] [ps2-audio] session=1 ee/io=8/1024 underruns=3 silent=512 backpressure=1 missed-refills=2
[    7.0002] [ps2-audio-queue] capacity/min/max=4096/24/2000
[    7.0003] [ps2-audio-rpc] session=1 submitted/accepted=4000/3900 zero/partial=1/2 stats/service=3/4 flight/pending=100/1 rebuffer/count-active=3/0
[    7.0004] [ps2-audio-rate] step-q15=16384 input/expanded=4000/7999
[    7.0004] [ps2-audio-pcm] peak=12345/23456 steps-ge16384=0/2 edge-peak=123/456 edge-ge16384=0/0
[    7.0004] [snes-bg-line-cache] hit/miss/bypass=36000/400/600 scroll=10 early-normal=33000
[    7.0004] [snes-bg-depth] chrrows 2bpp/4bpp/8bpp=13200/0/0
[    7.0004] [snes-ppu-stage] schema=snesdiag-v1 pct sync/info/off/map/chr/main/sub/cmath=30/0/0/2/8/2/0/0
[    7.0004] [snes-video] rendered/skipped=120/0
[    7.0004] [snes-gs-mmi-math] self-test=pass vectors=4096
[    7.0004] [ps2-cadence] session=1 host-hz=60 intervals=120 avg/max/tail=4915200/5300000/100 over105/150=1/0
[    7.0005] [snes-core-state] cpu pc/p/e/signal=C0063F/25/0/04 spc pc/psw=0003/0C
[    7.0006] [snes-cpu-state] f=120 pc=C0063F a/x/y/s/dp=1234/0000/0001/01ff/2100 db=00 p/e=25/0 signal=04 irq-delay=0 nmi-delay=0
[    7.0007] [snes-apu-state] f=120 pc=0003 a/x/y/sp/psw=01/02/03/EF/0C cycles=-2 rom=0
[    7.0008] [snes-apu-ports] f=120 cpu-to-spc=01/02/03/04 spc-to-cpu=05/06/07/08
[    8.0000] [ps2-frame] incomplete line
""")
        self.assertTrue(p["boot"])
        self.assertEqual(p["rom"][0]["crc32"], "1234ABCD")
        self.assertEqual(len(p["frames"]), 1)
        self.assertEqual(p["core"][0]["frame"], 120)
        self.assertAlmostEqual(p["core"][0]["core_ms"], 12.472669813)
        self.assertEqual(p["perf"][0]["mix"], 16)
        self.assertEqual(p["cpu_split"][0]["cpu_no_sync_cycles"],1900000)
        self.assertAlmostEqual(p["cpu_split"][0]["cpu_ms"],2000000*1000/lab.CLOCK_HZ)
        self.assertEqual(p["wram_poll"][0]["iterations"],15000)
        self.assertEqual(p["vblank_poll"][0]["frame"],120)
        self.assertEqual(p["cpu_spans"][0]["move_bytes"],8000)
        self.assertAlmostEqual(p["cpu_apu"][0]["cpu_no_ppu_spc_ms"],1500000*1000/lab.CLOCK_HZ)
        self.assertEqual(p["core_states"][0]["frame"], 120)
        self.assertEqual(p["core_states"][0]["spc_pc"], "0003")
        self.assertEqual(p["cpu_detail"][0]["dp"], "2100")
        self.assertEqual(p["apu_detail"][0]["cycles"], -2)
        self.assertEqual(p["apu_ports"][0]["spc_to_cpu"], ["05","06","07","08"])
        self.assertAlmostEqual(p["frames"][0]["guest_work_ms"], 1000/150)
        self.assertEqual(p["audio"][0]["underruns"], 3)
        self.assertEqual(p["audio"][0]["silent"], 512)
        self.assertEqual(p["queue"][0]["capacity"], 4096)
        self.assertEqual(p["rpc"][0]["accepted"], 3900)
        self.assertEqual(p["cadence"][0]["guest_display_fps"], 60)
        self.assertEqual(p["audio_rate"][0]["step_q15"], 16384)
        self.assertEqual(p["audio_rate"][0]["frame"], 120)
        self.assertEqual(p["audio_pcm"][0]["out_large"], 2)
        self.assertEqual(p["audio_pcm"][0]["frame"], 120)
        self.assertEqual(lab.parse_log("")["audio_pcm"], [])
        self.assertEqual(p["bg_line_cache"][0]["early_hits"], 33000)
        self.assertEqual(p["bg_depth"][0]["rows_2bpp"], 13200)
        self.assertEqual(p["ppu_stage"][0]["chr"], 8)
        self.assertEqual(p["video_counts"][0]["skipped"], 0)
        self.assertEqual(p["gs_stage"][0]["copy_cycles"], 7311)
        self.assertEqual(p["gs_stage"][0]["frame"], 120)
        self.assertEqual(p["gs_pixels"][0]["samples"], 6720)
        self.assertEqual(p["gs_pixels"][0]["frame"], 120)
        self.assertEqual(p["gs_pixels"][0]["mismatch"], 0)
        self.assertEqual(p["gs_mmi"][0]["status"], "pass")
        self.assertEqual(p["gs_mmi"][0]["vectors"], 4096)
        self.assertEqual(lab.parse_log("")["gs_pixels"], [])
        self.assertEqual(lab.parse_log("[snes-bg-line-cache] hit/miss/bypass=1/2/3 scroll=4 early-mode1=5")["bg_line_cache"][0]["early_hits"], 5)
        self.assertFalse(lab.parse_log("")["boot"])

if __name__ == "__main__":
    unittest.main()
