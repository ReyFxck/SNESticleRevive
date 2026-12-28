#!/usr/bin/env python3
"""Count mainline commits; side branches merged into main count once."""
import subprocess
import sys

def git(*args):
    return subprocess.check_output(["git", *args], text=True).strip()

def age(base, head):
    base = git("rev-parse", "--verify", base + "^{commit}")
    history = git("rev-list", "--first-parent", head).splitlines()
    if base not in history:
        raise ValueError("release is not an ancestor on main's first-parent history")
    return history.index(base)

if __name__ == "__main__":
    try:
        print(age(sys.argv[1], sys.argv[2]))
    except (ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
