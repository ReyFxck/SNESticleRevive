#!/usr/bin/env python3
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

from release_policy import age

ROOT = Path(__file__).resolve().parents[2]

class ReleasePolicy(unittest.TestCase):
    def test_planner_expiration_and_guard(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            work = base / "work"
            remote = base / "remote.git"
            work.mkdir()
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=work, stderr=subprocess.STDOUT, text=True).strip()
            git("init", "-b", "main")
            git("config", "user.name", "CI test")
            git("config", "user.email", "ci@example.invalid")
            git("init", "--bare", str(remote))
            git("remote", "add", "origin", str(remote))
            (work / "tools/ci").mkdir(parents=True)
            for name in ("release-channel.sh", "release_policy.py"):
                shutil.copy(ROOT / "tools/ci" / name, work / "tools/ci" / name)
            (work / "docs/releases").mkdir(parents=True)
            (work / "docs/releases/1.1.2-pre1.md").write_text("preview notes")
            git("add", ".")
            git("commit", "-m", "preview")
            mock = base / "gh"
            mock.write_text("""#!/bin/bash
set -eu
if [[ "$1 $2" == 'release view' ]]; then
  printf '%s\n' "$MOCK_RELEASE"
elif [[ "$1 $2" == 'release delete' ]]; then
  [[ "$3 $4 $5" == 'nightly --cleanup-tag --yes' ]]
  echo delete >> "$MOCK_CALLS"
  git push origin :refs/tags/nightly >/dev/null 2>&1
else
  exit 1
fi
""")
            mock.chmod(0o755)
            calls = base / "calls"
            output = base / "output"
            marker = '{"body":"<!-- snesticle-auto-nightly-v1 -->","isPrerelease":true,"tagName":"nightly"}'
            def plan(expected, release=marker, ok=True):
                git("push", "origin", "main", "--tags")
                output.write_text("")
                env = dict(os.environ, PATH=str(base)+":"+os.environ["PATH"],
                           GITHUB_REF="refs/heads/main", GITHUB_SHA=git("rev-parse", "HEAD"),
                           GITHUB_OUTPUT=str(output), MOCK_RELEASE=release, MOCK_CALLS=str(calls))
                r = subprocess.run(["bash", "tools/ci/release-channel.sh", "plan"],
                                   cwd=work, env=env, text=True, capture_output=True)
                self.assertEqual(r.returncode == 0, ok, r.stdout+r.stderr)
                if ok:
                    self.assertEqual(output.read_text(), "publish="+expected+"\n")
            plan("preview")
            git("tag", "1.1.2-pre1")
            for i in range(4):
                git("commit", "--allow-empty", "-m", str(i))
            plan("none")
            git("commit", "--allow-empty", "-m", "fifth")
            plan("nightly")
            git("tag", "nightly")
            for i in range(4):
                git("commit", "--allow-empty", "-m", "next "+str(i))
            plan("none")
            self.assertFalse(calls.exists())
            git("commit", "--allow-empty", "-m", "fifth")
            plan("", release='{"body":"manual","isPrerelease":true,"tagName":"nightly"}', ok=False)
            self.assertFalse(calls.exists())
            plan("nightly")
            self.assertEqual(calls.read_text(), "delete\n")
            self.assertIn("1.1.2-pre1", git("ls-remote", "--tags", "origin"))
            self.assertNotIn("refs/tags/nightly", git("ls-remote", "--tags", "origin"))

    def test_mainline_age(self):
        cwd = Path.cwd()
        with tempfile.TemporaryDirectory() as tmp:
            try:
                os.chdir(tmp)
                def git(*args):
                    return subprocess.check_output(["git", *args], stderr=subprocess.STDOUT, text=True).strip()
                git("init", "-b", "main")
                git("config", "user.name", "CI test")
                git("config", "user.email", "ci@example.invalid")
                git("commit", "--allow-empty", "-m", "preview")
                git("tag", "1.1.2-pre1")
                for i in range(4):
                    git("commit", "--allow-empty", "-m", str(i))
                self.assertEqual(age("1.1.2-pre1", "HEAD"), 4)
                git("checkout", "-b", "side")
                for i in range(7):
                    git("commit", "--allow-empty", "-m", f"side {i}")
                git("tag", "side-tip")
                git("checkout", "main")
                git("merge", "--no-ff", "side", "-m", "merge")
                self.assertEqual(age("1.1.2-pre1", "HEAD"), 5)
                with self.assertRaises(ValueError):
                    age("side-tip", "HEAD")
                git("tag", "nightly")
                for i in range(4):
                    git("commit", "--allow-empty", "-m", str(i))
                self.assertEqual(age("nightly", "HEAD"), 4)
                git("commit", "--allow-empty", "-m", "fifth")
                self.assertEqual(age("nightly", "HEAD"), 5)
            finally:
                os.chdir(cwd)

if __name__ == "__main__":
    unittest.main()
