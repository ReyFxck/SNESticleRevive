#!/usr/bin/env python3
# Copyright (c) 1997-2004-2022 Icer Addis
# Re-Worked By ReyFxck, Claude Aí, ChatGPT
# Tests the snesdiag-v1 text-log analyzer.

import unittest

from analyze import analyze_lines, render_text

class AnalyzeTest(unittest.TestCase):
    def test_prefixed_log_and_anomalies(self):
        report = analyze_lines(
            [
                "EE_SIO: [rom-map] final lo=5 hi=2 mapper=LoROM title='TEST GAME'\n",
                "EE_SIO: [snes-diag] schema=snesdiag-v1 level=2 window=120\n",
                "[snes-frame] f=120 host-target=60 slow=3 capacity=57.5 fps\n",
                "[snes-perf] cpu=40% ppu=61% gsu=0% apu=9% mix=8% mdma=2% hdma=3%\n",
                "[snes-raster] ppu queued/applied/full=9/9/2 hdma lines/active/xfer=0/0/0\n",
                "[snes-sync] ppu calls/lines=2/224 dma starts=4 read=0 wrap=1 max=544\n",
                "[snes-audio] samples=64000 avg/frame=533 mix calls/zero=120/1 min/max=533/534\n",
                "[snes-video] rendered/skipped=118/2\n",
                "[snes-sdd1] dma/bytes/remaps/source-fail=5/4096/2/1 seg=0/1/2/3\n",
                "[snes-gs-deep] mismatch stage/copy=1/0\n",
                "[snes-capture] schema=snesdiag-v1 begin f=121 reasons=82 manual/slow/queue/dma/obj/skip/audio/chip=0/1/0/0/0/0/0/1\n",
            ]
        )
        self.assertEqual(report["stats"]["windows"], 1)
        self.assertEqual(report["roms"], {"TEST GAME (LoROM)": 1})
        self.assertEqual(report["stats"]["slow_frames"], 3)
        self.assertEqual(report["stats"]["ppu_queue_full"], 2)
        self.assertEqual(report["stats"]["sdd1_source_fail"], 1)
        self.assertEqual(report["capture_reasons"], {"slow-frame": 1, "chip": 1})
        self.assertEqual(report["hotspots"][0]["name"], "ppu")
        self.assertTrue(any(item["severity"] == "ERROR" for item in report["findings"]))

    def test_sa1_hotpath_and_dropped(self):
        report = analyze_lines([
            "[snes-diag] schema=snesdiag-v1 level=1 window=30",
            "[snes-perf] cpu=30% sa1=65% ppu=10%",
            "[snes-sa1-hot] advance/noadvance/samples=640/3/10 sample-cycles bus/step/irq=100/500/50",
            "[snes-cpu-poll] iterations vblank/iram=1200/300",
            "[snes-cpu-poll] iterations vblank/iram=800/100",
            "[snes-sa1-bus] conflict-ticks=1 dropped-events=7",
            "[snes-sa1-bus] conflict-ticks=2 dropped-events=7",
        ])
        self.assertEqual(report["hotspots"][0]["name"], "sa1")
        self.assertEqual(report["stats"]["sa1_samples"], 10)
        self.assertEqual(report["stats"]["sa1_step_cycles"], 500)
        self.assertEqual(report["stats"]["sa1_dropped_peak"], 7)
        self.assertEqual(report["stats"]["scpu_poll_vblank"], 2000)
        self.assertEqual(report["stats"]["scpu_poll_iram"], 400)
        self.assertTrue(any(x["code"] == "sa1-bus-overflow" for x in report["findings"]))

    def test_perf_split(self):
        report = analyze_lines([
            "[snes-diag] schema=snesdiag-v1 level=2 window=30",
            "[snes-perf-split] f=30 avg-cpu/sync/no-sync=100/20/80 avg-hdma/sync/no-sync=150/100/50 cgram-fast/total=5/10",
            "[snes-perf-split] f=60 avg-cpu/sync/no-sync=200/40/160 avg-hdma/sync/no-sync=250/200/50 cgram-fast/total=10/20 cgadd-fast=13 group-bytes=24 queue-only-syncs=11 queue-only-avg=99",
            "[snes-gs] frames/lines=30/6720 avgcyc sync/copy/kick=10/20/2",
            "[snes-perf-split] incomplete line",
        ])
        stats = report["stats"]
        self.assertEqual(stats["perf_split_windows"], 2)
        self.assertEqual(stats["split_hdma_sync"], 300)
        self.assertEqual(stats["hdma_cgram_fast_bytes"], 15)
        text = render_text(report)
        self.assertIn("HDMA avg cycles total/nested PPU sync/no sync=200/150/50", text)
        self.assertIn("HDMA CGRAM fast/total=15/30 (50.0%)", text)
        self.assertIn("HDMA CGADD direct=13 mapped group bytes=24", text)
        self.assertIn("PPU queue-only syncs=11 avg ticks/frame=99", text)
        self.assertIn("GS blend EE avg ticks/frame sync/copy/kick=2240/4480/448", text)

    def test_gs_black_spans_use_exact_ticks(self):
        report = analyze_lines([
            "[snes-diag] schema=snesdiag-v1 level=2 window=120",
            "[snes-gs] frames/lines=120/26880 avgcyc sync/copy/kick=999/999/999 "
            "black-lines=26880 black-spans=120 ticks-sync/copy/kick=1200/0/2400 sync-calls=240",
        ])
        stats = report["stats"]
        self.assertEqual(stats["gs_sync_ticks"], 1200)
        self.assertEqual(stats["gs_copy_ticks"], 0)
        self.assertEqual(stats["gs_kick_ticks"], 2400)
        self.assertEqual(stats["gs_exact_windows"], 1)
        output = render_text(report)
        self.assertIn("GS blend EE avg ticks/frame sync/copy/kick=10/0/20", output)
        self.assertIn("26880/120 (224.0 rows per span)", output)

    def test_missing_window_is_reported(self):
        report = analyze_lines(["ordinary emulator log\n"])
        self.assertEqual(report["findings"][0]["code"], "no-window")

if __name__ == "__main__":
    unittest.main()
