#!/usr/bin/env python3
"""Exercise content validation with real GNU make/GCC in fresh build trees."""
import contextlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from object_cache import restore, save


class ObjectCacheTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        base = Path(self.tmp.name)
        self.root = base / "checkout"
        self.build = self.root / "build"
        self.cache = base / "cache"
        self.sdk = base / "ps2dev"
        self.root.mkdir()
        for name in ("ee", "ps2sdk", "gsKit"):
            (self.sdk / name).mkdir(parents=True)
        (self.sdk / "ee/compiler").write_text("toolchain v1")
        (self.root / "src").mkdir()
        self.put("src/common.h", "#define VALUE 3\n")
        self.put("src/a.c", '#include "common.h"\nint a(void){return VALUE+MODE;}\n')
        self.put("src/b.c", "int b(void){return MODE;}\n")
        self.put("Makefile", """MODE ?= 1
OBJ := build/a.o build/b.o
.PHONY: all FORCE
all: $(OBJ)
FORCE:
build/.meta/compile-mode.txt: FORCE
	@mkdir -p build/.meta
	@echo $(MODE) > $@.new
	@cmp -s $@.new $@ || mv $@.new $@
	@rm -f $@.new
$(OBJ): build/.meta/compile-mode.txt
build/%.o: src/%.c
	@echo COMPILE $<
	gcc -DMODE=$(MODE) -MMD -MP -c $< -o $@
-include $(OBJ:.o=.d)
""")
        self.run_cmd("git", "init", "-q")
        self.run_cmd("git", "add", "Makefile", "src")
        self.assertEqual(self.make(), 2)
        with contextlib.redirect_stdout(io.StringIO()):
            save(self.root, self.build, self.sdk, self.cache)

    def put(self, name, content):
        (self.root / name).write_text(content)

    def run_cmd(self, *args):
        return subprocess.check_output(args, cwd=self.root, text=True)

    def make(self, mode=1):
        return self.run_cmd("make", "-s", "-j2", f"MODE={mode}").count("COMPILE ")

    def fresh(self, mode=1):
        shutil.rmtree(self.build)
        # Model the new checkout's fresh timestamps, not the old archive's.
        for path in (self.root / "src").iterdir():
            os.utime(path, None)
        self.run_cmd("make", "-s", f"MODE={mode}", "build/.meta/compile-mode.txt")
        with contextlib.redirect_stdout(io.StringIO()):
            restore(self.root, self.build, self.sdk, self.cache)
        return len(list(self.build.glob("*.o")))

    def test_fresh_checkout_skips_all_compilations(self):
        self.assertEqual(self.fresh(), 2)
        self.assertEqual(self.make(), 0)

    def test_changed_source_rebuilds_only_it(self):
        self.put("src/b.c", "int b(void){return MODE+9;}\n")
        self.assertEqual(self.fresh(), 1)
        self.assertEqual(self.make(), 1)
        warm = (self.build / "b.o").read_bytes()
        shutil.rmtree(self.build)
        self.assertEqual(self.make(), 2)
        self.assertEqual(warm, (self.build / "b.o").read_bytes())

    def test_changed_header_rebuilds_dependents(self):
        self.put("src/common.h", "#define VALUE 7\n")
        self.assertEqual(self.fresh(), 1)
        self.assertEqual(self.make(), 1)

    def test_flags_change_rebuilds_all(self):
        self.assertEqual(self.fresh(mode=2), 0)
        self.assertEqual(self.make(mode=2), 2)

    def test_compiler_change_invalidates_snapshot(self):
        (self.sdk / "ee/compiler").write_text("toolchain v2")
        self.assertEqual(self.fresh(), 0)
        self.assertEqual(self.make(), 2)

    def test_build_rule_change_invalidates_snapshot(self):
        with (self.root / "Makefile").open("a") as stream:
            stream.write("# different build rules\n")
        self.assertEqual(self.fresh(), 0)
        self.assertEqual(self.make(), 2)

    def test_added_header_invalidates_snapshot(self):
        self.put("src/new.h", "#define NEW 1\n")
        self.run_cmd("git", "add", "src/new.h")
        self.assertEqual(self.fresh(), 0)
        self.assertEqual(self.make(), 2)

    def test_corrupted_object_is_not_reused(self):
        (self.cache / "a.o").write_bytes(b"corrupt")
        self.assertEqual(self.fresh(), 1)
        self.assertEqual(self.make(), 1)

    def test_corrupted_dependency_is_not_reused(self):
        (self.cache / "a.d").write_text("a.o: src/b.c\n")
        self.assertEqual(self.fresh(), 1)
        self.assertEqual(self.make(), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
