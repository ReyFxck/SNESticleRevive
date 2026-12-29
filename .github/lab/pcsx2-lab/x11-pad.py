#!/usr/bin/env python3
"""Pulse a normal PCSX2 keyboard-bound pad key on an isolated X11 display.

Run within run-isolated-display.sh, sharing the same DISPLAY/XAUTHORITY
as PCSX2. This is a host input, not a deterministic guest-frame event.
"""
import argparse
import ctypes as C
import os
import re
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("key", choices=("l", "k", "j", "i", "Return", "BackSpace", "Up", "Down", "Left", "Right", "q", "e", "1", "3", "1+l"))
    parser.add_argument("hold", type=float, nargs="?", default=1.2)
    args = parser.parse_args()
    if os.environ.get("SNES_ISOLATED_DISPLAY") != "1" or not os.environ.get("DISPLAY"):
        parser.error("use only inside the isolated virtual display")
    if not 0.05 <= args.hold <= 5:
        parser.error("hold must be 0.05–5 seconds")

    # Only focus a PCSX2 window, never another application.
    tree = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
    wins = []
    for line in tree.splitlines():
        m = re.match(r'\s*(0x[0-9a-fA-F]+)\s+(.*?):\s+\(.*\).*?\s(\d+)x(\d+)\+', line)
        if m and any(name in line.lower() for name in ("pcsx2-qt", "\"apprun\"")):
            w, h = int(m[3]), int(m[4])
            if w >= 250 and h >= 200:
                wins.append((w * h, int(m[1], 16)))
    if not wins:
        parser.error("no PCSX2 rendering window")

    x = C.CDLL("libX11.so.6")
    t = C.CDLL("libXtst.so.6")
    x.XOpenDisplay.argtypes = [C.c_char_p]
    x.XOpenDisplay.restype = C.c_void_p
    x.XStringToKeysym.argtypes = [C.c_char_p]
    x.XStringToKeysym.restype = C.c_ulong
    x.XKeysymToKeycode.argtypes = [C.c_void_p, C.c_ulong]
    x.XKeysymToKeycode.restype = C.c_uint
    x.XSetInputFocus.argtypes = [C.c_void_p, C.c_ulong, C.c_int, C.c_ulong]
    x.XRaiseWindow.argtypes = [C.c_void_p, C.c_ulong]
    x.XFlush.argtypes = [C.c_void_p]
    x.XCloseDisplay.argtypes = [C.c_void_p]
    t.XTestFakeKeyEvent.argtypes = [C.c_void_p, C.c_uint, C.c_int, C.c_ulong]
    d = x.XOpenDisplay(None)
    if not d:
        parser.error("cannot open isolated display")
    try:
        _, win = max(wins)
        x.XRaiseWindow(d, win)
        x.XSetInputFocus(d, win, 2, 0)
        x.XFlush(d)
        keys = [x.XKeysymToKeycode(d, x.XStringToKeysym(k.encode())) for k in args.key.split("+")]
        if not all(keys):
            parser.error("unsupported X11 key")
        for key in keys:
            t.XTestFakeKeyEvent(d, key, 1, 0)
        x.XFlush(d)
        try:
            time.sleep(args.hold)
        finally:
            for key in reversed(keys):
                t.XTestFakeKeyEvent(d, key, 0, 0)
            x.XFlush(d)
    finally:
        x.XCloseDisplay(d)


if __name__ == "__main__":
    main()

