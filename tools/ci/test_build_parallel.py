#!/usr/bin/env python3
"""Exercise real Makefile recipes with a fake cross-toolchain (no SDK needed)."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCES = (
    "src/platform/ps2/system/mainloop_init.cpp",
    "src/platform/ps2/system/mainloop_menu_runtime.cpp",
    "src/modules/audio/audio_log.c",
    "src/snes/core/snes.cpp",
    "src/snes/core/sndma.cpp",
    "src/snes/cpu/sncpu.c",
    "src/snes/ppu/snppublend_gs.cpp",
)

COMPILER = """#!/usr/bin/env python3
import json, os, pathlib, sys, time
args = sys.argv[1:]
if "-o" in args:
    out = pathlib.Path(args[args.index("-o")+1])
    if "-c" in args:
        start = time.monotonic()
        time.sleep(0.15)
        out.write_text("fixture object")
        out.with_suffix(".d").write_text(str(out)+": "+args[args.index("-c")+1]+"\\n")
        event = dict(start=start, end=time.monotonic(), args=args)
        with open(os.environ["FAKE_COMPILER_LOG"], "a") as f:
            f.write(json.dumps(event)+"\\n")
    else:
        out.write_text("fixture link")
"""

class BuildParallel(unittest.TestCase):
    def test_jobs_and_incremental_flags(self):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            compiler = work / "fake-compiler"
            compiler.write_text(COMPILER)
            compiler.chmod(0o755)
            sdk = work / "ps2dev"
            (sdk / "ps2sdk/iop/irx").mkdir(parents=True)
            (sdk / "ee/bin").mkdir(parents=True)
            (sdk / "ee/bin/ee-gcc").symlink_to(compiler)
            log = work / "compiler.jsonl"
            env = dict(os.environ, FAKE_COMPILER_LOG=str(log))
            # Respect outer CI environment without inheriting another make's jobserver.
            env.pop("MAKEFLAGS", None)
            env.pop("MFLAGS", None)
            common = [
                "make", "--no-print-directory", "COLOR=0", "AUTO_INSTALL=no",
                "OBJ_DIR="+str(work/"obj"), "PS2DEV="+str(sdk),
                "PS2SDK="+str(sdk/"ps2sdk"), "EE_CC="+str(compiler),
                "EE_CXX="+str(compiler), "EE_STRIP=true",
                "SRCS="+" ".join(SOURCES), "JOBS=1", "LOAD_LIMIT=",
                "COMPILER_LAUNCHER=", "PACK=0",
            ]
            def run(*options):
                log.write_text("")
                result = subprocess.run(common+list(options)+["fast"],
                    cwd=ROOT, env=env, text=True, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT)
                self.assertEqual(result.returncode, 0, result.stdout)
                self.assertNotIn("jobserver unavailable", result.stdout)
                self.assertNotIn("resetting jobserver", result.stdout)
                return [json.loads(line) for line in log.read_text().splitlines()]
            events=run("-j3")
            self.assertEqual(len(events), len(SOURCES))
            peak=max(sum(e["start"] <= t["start"] < e["end"] for e in events) for t in events)
            self.assertGreaterEqual(peak, 2, "outer -j3 was overridden by JOBS=1")
            self.assertLessEqual(peak, 3)
            for e in events:
                args=e["args"]
                source=args[args.index("-c")+1]
                has_timestamp=any(x.startswith("-DBUILD_TIME=") for x in args)
                self.assertEqual(has_timestamp, "mainloop_" in source)
                self.assertIn("-DSNDBG_LOG=0", args)
                self.assertIn("-DSNES_CARRIER_NATIVE_HIRES=0", args)
            self.assertEqual(run("-j3"), [], "unchanged build must be incremental")
            events=run("-j3", "BUILD_REVISION=fixture-revision", "BUILD_VARIANT=diag1")
            self.assertEqual(len(events), 1)
            args=events[0]["args"]
            self.assertEqual(args[args.index("-c")+1], "src/modules/audio/audio_log.c")
            self.assertIn('-DBUILD_REVISION="fixture-revision"', args)
            self.assertIn('-DBUILD_VARIANT="diag1"', args)
            self.assertEqual(run("-j3", "BUILD_REVISION=fixture-revision", "BUILD_VARIANT=diag1"), [])
            self.assertEqual(len(run("-j3")), 1)
            events=run("SNES_DIAGNOSTICS=2")
            self.assertEqual(len(events), len(SOURCES))
            self.assertTrue(all("-DSNDBG_DEEP=1" in e["args"] for e in events))
            peak=max(sum(e["start"] <= t["start"] < e["end"] for e in events) for t in events)
            self.assertEqual(peak,1,"JOBS=1 without -j must remain serial")
            events=run("JOBS=3","SNES_DIAGNOSTICS=1")
            self.assertEqual(len(events), len(SOURCES))
            peak=max(sum(e["start"] <= t["start"] < e["end"] for e in events) for t in events)
            self.assertGreaterEqual(peak,2)
            self.assertLessEqual(peak,3)
            events=run("-j3","SNES_DIAGNOSTICS=1","SNES_CARRIER_NATIVE_HIRES=1")
            self.assertEqual(len(events), len(SOURCES))
            self.assertTrue(all("-DSNES_CARRIER_NATIVE_HIRES=1" in e["args"] for e in events))
            self.assertEqual(run("-j3","SNES_DIAGNOSTICS=1","SNES_CARRIER_NATIVE_HIRES=1"), [])
            events=run("-j3","SNES_DIAGNOSTICS=1")
            self.assertEqual(len(events), len(SOURCES))
            self.assertTrue(all("-DSNES_CARRIER_NATIVE_HIRES=0" in e["args"] for e in events))
            print("[build-test] inherited -j3, JOBS=3, serial JOBS=1, per-file timestamp, incremental reuse, diagnostic and carrier rebuild: PASS")

if __name__ == "__main__":
    unittest.main()
