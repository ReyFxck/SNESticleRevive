#!/usr/bin/env python3
"""Exercise stock SNESticle PS2 ELFs on a private virtual X11 display.

Navigate the normal ROM browser with a private user-provided ROM and
observe real game progress; no generated fixture or test-only guest branch.
"""
import argparse
import binascii
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import struct
import sys
import tempfile
import time

ASSETS = Path(__file__).with_name("pcsx2-lab")
VARIANTS = {"release": "SNESticle.elf", "diag1": "SNESticle-diag1.elf",
            "diag2": "SNESticle-diag2.elf"}
CLOCK_HZ = 294912000
PAD_KEYS = {"l", "k", "j", "i", "Return", "BackSpace", "Up", "Down", "Left", "Right", "q", "e", "1", "3", "1+l"}
STATE = re.compile(r"\[snes-core-state\] cpu pc/p/e/signal=([0-9A-Fa-f]{6})/([0-9A-Fa-f]{2})/(\d+)/([0-9A-Fa-f]{2}) spc pc/psw=([0-9A-Fa-f]{4})/([0-9A-Fa-f]{2})")
CPU_DETAIL = re.compile(r"\[snes-cpu-state\] f=(\d+) pc=([0-9A-Fa-f]{6}) a/x/y/s/dp=([0-9A-Fa-f]{4})/([0-9A-Fa-f]{4})/([0-9A-Fa-f]{4})/([0-9A-Fa-f]{4})/([0-9A-Fa-f]{4}) db=([0-9A-Fa-f]{2}) p/e=([0-9A-Fa-f]{2})/(\d+) signal=([0-9A-Fa-f]{2}) irq-delay=(\d+) nmi-delay=(\d+)")
APU_DETAIL = re.compile(r"\[snes-apu-state\] f=(\d+) pc=([0-9A-Fa-f]{4}) a/x/y/sp/psw=([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2}) cycles=(-?\d+) rom=(\d+)")
APU_PORTS = re.compile(r"\[snes-apu-ports\] f=(\d+) cpu-to-spc=([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2}) spc-to-cpu=([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})/([0-9A-Fa-f]{2})")
STAMP = re.compile(r"^\[\s*(\d+\.\d+)\]")
FRAME = re.compile(r"\[ps2-frame\] session=(\d+) input=(\d+) host-hz=(\d+) display-frames=(\d+) count avg loop/prep/submit/flip=(\d+)/(\d+)/(\d+)/(\d+) work min/avg/max=(\d+)/(\d+)/(\d+)")
AUDIO = re.compile(r"\[ps2-audio\] session=(\d+) ee/io=(\d+)/(\d+) underruns=(\d+) silent=(\d+) backpressure=(\d+) missed-refills=(\d+)")
AUDIO_SPU2 = re.compile(r"\[ps2-audio-spu2\] refills=(\d+) started/paused=(\d+)/(\d+)")
AUDIO_RATE = re.compile(r"\[ps2-audio-rate\] step-q15=(\d+) input/expanded=(\d+)/(\d+)")
AUDIO_PCM = re.compile(r"\[ps2-audio-pcm\] peak=(\d+)/(\d+) steps-ge16384=(\d+)/(\d+) edge-peak=(\d+)/(\d+) edge-ge16384=(\d+)/(\d+)")
BG_LINE_CACHE = re.compile(r"\[snes-bg-line-cache\] hit/miss/bypass=(\d+)/(\d+)/(\d+) scroll=(\d+) early-(?:mode1|normal)=(\d+)")
BG_DEPTH = re.compile(r"\[snes-bg-depth\] chrrows 2bpp/4bpp/8bpp=(\d+)/(\d+)/(\d+)")
PPU_STAGE = re.compile(r"\[snes-ppu-stage\] schema=snesdiag-v1 pct sync/info/off/map/chr/main/sub/cmath=(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)")
GS_STAGE = re.compile(r"\[snes-gs\] frames/lines=(\d+)/(\d+) avgcyc sync/copy/kick=(\d+)/(\d+)/(\d+)")
GS_PIXEL = re.compile(r"\[snes-gs-pixels\] samples/mismatch/backdrop/backdrop-blue/blue=(\d+)/(\d+)/(\d+)/(\d+)/(\d+) lut-repairs=(\d+)")
GS_MMI = re.compile(r"\[snes-gs-mmi-math\] self-test=(\w+) vectors=(\d+)")
VIDEO_COUNTS = re.compile(r"\[snes-video\] rendered/skipped=(\d+)/(\d+)")
QUEUE = re.compile(r"\[ps2-audio-queue\] capacity/min/max=(\d+)/(\d+)/(\d+)")
RPC = re.compile(r"\[ps2-audio-rpc\] session=(\d+) submitted/accepted=(\d+)/(\d+) zero/partial=(\d+)/(\d+) stats/service=(\d+)/(\d+) flight/pending=(\d+)/(\d+) rebuffer/count-active=(\d+)/(\d+)")
CORE = re.compile(r"\[snes-frame\] f=(\d+) rom-video=(\w+) host-target=(\d+) budget=(\d+) cycles min/avg/max=(\d+)/(\d+)/(\d+) slow=(\d+) threshold=105% capacity=([\d.]+) fps")
PERF = re.compile(r"\[snes-perf\] diag=(\w+) f=(\d+) avg=(\d+) capacity=([\d.]+) fps peak=(\d+)% cpu=(\d+)% ppu=(\d+)% sa1=(\d+)% gsu=(\d+)% apu=(\d+)% mix=(\d+)% mdma=(\d+)% hdma=(\d+)%")
CPU_SPLIT = re.compile(r"\[snes-perf-split\] f=(\d+) avg-cpu/sync/no-sync=(\d+)/(\d+)/(\d+) avg-hdma/sync/no-sync=(\d+)/(\d+)/(\d+)")
WRAM_POLL = re.compile(r"\[snes-cpu-wram-poll\] iterations=(\d+)")
VBLANK_POLL = re.compile(r"\[snes-cpu-vblank-poll\] iterations=(\d+)")
CPU_SPANS = re.compile(r"\[snes-cpu-spans\] move-bytes=(\d+) apu-reads=(\d+)")
CPU_APU = re.compile(r"\[snes-cpu-apu\] f=(\d+) avg-nested-spc=(\d+) avg-no-ppu-spc=(\d+)")
CADENCE = re.compile(r"\[ps2-cadence\] session=(\d+) host-hz=(\d+) intervals=(\d+) avg/max/tail=(\d+)/(\d+)/(\d+) over105/150=(\d+)/(\d+)")

GSU_MOTION = re.compile(r"\[snes-gsu-motion\] dir=(\d+) frames=(\d+) slow=(\d+) max=(\d+) core=(\d+) gsu=(\d+) ppu=(\d+) retired=(\d+) outside=(\d+) fills=(\d+) source-end=(\d+)")
GSU_SYNC = re.compile(r"\[snes-gsu-sync\] active/idle/batch calls=(\d+)/(\d+)/(\d+) ticks=(\d+)/(\d+)/(\d+)")
GSU_BLOCK = re.compile(r"\[snes-gsu-block\] enabled=(\d+) runs=(\d+) retired=(\d+)")
GSU_KERNELS = re.compile(r"\[snes-gsu-kernels\] exact-store-runs=(\d+) exact-store-retired=(\d+) plot-runs=(\d+) plot-retired=(\d+)")
GSU_JIT = re.compile(r"\[snes-gsu-jit\] enabled=(\d+) runs=(\d+) retired=(\d+) compiled=(\d+)")
GSU_DISPATCH = re.compile(r"\[snes-gsu-dispatch\] fused=(\d+) fused-slow-fetch=(\d+) outside-fetch=(\d+) line-fills=(\d+)")
PPU_MODES = re.compile(r"\[snes-ppu-modes\] lines m0/m1/m2/m3/m4/m5/m6/m7=(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)")


def summarize_gsu_motion(records):
    """Use native source-frame totals, not rounded inclusive percentages.

    Require both directions of a complete report. Do not merge windows
    from different counter epochs or infer missing totals from zeroes.
    """
    out = []
    pending = None
    for row in records:
        if row["direction"] == 0:
            pending = row
            continue
        if (row["direction"] != 1 or pending is None or
                (pending["frame"], pending["source_end"]) !=
                (row["frame"], row["source_end"])):
            pending = None
            continue
        total = {key: pending[key] + row[key] for key in
                 ("frames", "core_ticks", "gsu_ticks", "ppu_ticks", "retired", "slow")}
        pending = None
        if not total["frames"] or total["gsu_ticks"] > total["core_ticks"]:
            continue
        denom = total["frames"] * CLOCK_HZ / 1000
        out.append({"frame": row["frame"], "source_end": row["source_end"],
                    **total, "core_ms": total["core_ticks"] / denom,
                    "gsu_ms": total["gsu_ticks"] / denom,
                    "non_gsu_ms": (total["core_ticks"] - total["gsu_ticks"]) / denom,
                    "ppu_ms": total["ppu_ticks"] / denom,
                    "retired_per_frame": total["retired"] / total["frames"]})
    return out


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def parse_log(log):
    frames, audio, queue, rpc, cadence, core, perf = [], [], [], [], [], [], []
    states, cpu_detail, apu_detail, apu_ports = [], [], [], []
    audio_rate, audio_spu2, audio_pcm, bg_line_cache, bg_depth, ppu_stage, video_counts = [], [], [], [], [], [], []
    gs_stage, gs_pixels, gs_mmi = [], [], []
    gs_pending = []
    gsu_motion, gsu_sync, gsu_block, gsu_kernels, gsu_jit, gsu_dispatch, ppu_modes = [], [], [], [], [], [], []
    cpu_split, wram_poll, vblank_poll, cpu_spans, cpu_apu = [], [], [], [], []
    for line in log.splitlines():
        stamp = STAMP.match(line)
        t = float(stamp[1]) if stamp else None
        m = CORE.search(line)
        if m:
            f, video, hz, budget, low, avg, high, slow, cap = m.groups()
            core.append({"frame": int(f), "video": video, "host_target": int(hz),
                         "budget": int(budget), "min_cycles": int(low),
                         "avg_cycles": int(avg), "max_cycles": int(high),
                         "slow": int(slow), "capacity_fps": float(cap),
                         "core_ms": int(avg)*1000/CLOCK_HZ, "wall_timestamp": t})
            # GS EndRender reports its just-finished window before the
            # corresponding snes-frame record, not after the previous one.
            for record in gs_pending:
                record["frame"] = int(f)
            gs_pending.clear()
        m = PERF.search(line)
        if m:
            name, f, avg, cap, *pct = m.groups()
            perf.append({"diag": name, "frame": int(f), "avg_cycles": int(avg),
                         "capacity_fps": float(cap),
                         **dict(zip("peak cpu ppu sa1 gsu apu mix mdma hdma".split(), map(int,pct)))})
        m = CPU_SPLIT.search(line)
        if m:
            record = dict(zip("frame cpu_cycles cpu_sync_cycles cpu_no_sync_cycles hdma_cycles hdma_sync_cycles hdma_no_sync_cycles".split(), map(int,m.groups())))
            record["cpu_no_sync_ms"] = record["cpu_no_sync_cycles"] * 1000 / CLOCK_HZ
            record["cpu_ms"] = record["cpu_cycles"] * 1000 / CLOCK_HZ
            cpu_split.append(record)
        m = CPU_APU.search(line)
        if m:
            record = dict(zip("frame nested_spc_cycles cpu_no_ppu_spc_cycles".split(), map(int,m.groups())))
            record["nested_spc_ms"] = record["nested_spc_cycles"] * 1000 / CLOCK_HZ
            record["cpu_no_ppu_spc_ms"] = record["cpu_no_ppu_spc_cycles"] * 1000 / CLOCK_HZ
            cpu_apu.append(record)
        m = STATE.search(line)
        if m:
            pc,p,e,signal,spc,psw = m.groups()
            states.append({"frame": core[-1]["frame"] if core else None,
                           "cpu_pc": pc.upper(), "cpu_p": p.upper(), "cpu_e": int(e),
                           "cpu_signal": signal.upper(), "spc_pc": spc.upper(),
                           "spc_psw": psw.upper(), "wall_timestamp": t})
        m = CPU_DETAIL.search(line)
        if m:
            f,pc,a,x,y,sp,dp,db,p,e,signal,irq,nmi = m.groups()
            cpu_detail.append({"frame": int(f), "pc": pc.upper(), "a": a, "x": x,
                               "y": y, "sp": sp, "dp": dp, "db": db, "p": p,
                               "e": int(e), "signal": signal, "irq_delay": int(irq),
                               "nmi_delay": int(nmi), "wall_timestamp": t})
        m = APU_DETAIL.search(line)
        if m:
            f,pc,a,x,y,sp,psw,cycles,rom = m.groups()
            apu_detail.append({"frame": int(f), "pc": pc.upper(), "a": a, "x": x,
                               "y": y, "sp": sp, "psw": psw, "cycles": int(cycles),
                               "rom_enabled": int(rom), "wall_timestamp": t})
        m = APU_PORTS.search(line)
        if m:
            f,*ports = m.groups()
            apu_ports.append({"frame": int(f), "cpu_to_spc": ports[:4],
                              "spc_to_cpu": ports[4:], "wall_timestamp": t})
        match = GS_MMI.search(line)
        if match:
            gs_mmi.append({"status": match[1], "vectors": int(match[2]), "wall_timestamp": t})
        for pattern, bucket, keys in (
            (GS_STAGE, gs_stage, "frames lines sync_cycles copy_cycles kick_cycles"),
            (GS_PIXEL, gs_pixels, "samples mismatch backdrop backdrop_blue blue lut_repairs"),
            (FRAME, frames, "session input host_hz display_frames loop prep submit flip min_work avg_work max_work"),
            (AUDIO, audio, "session ee_frames iop_frames underruns silent backpressure missed_refills"),
            (QUEUE, queue, "capacity min max"),
            (RPC, rpc, "session submitted accepted zero partial stats service inflight pending rebuffer active"),
            (CADENCE, cadence, "session host_hz intervals avg max tail over105 over150"),
            (AUDIO_RATE, audio_rate, "step_q15 input_frames expanded_frames"),
            (AUDIO_PCM, audio_pcm, "in_peak out_peak in_large out_large in_edge_peak out_edge_peak in_edge_large out_edge_large"),
            (AUDIO_SPU2, audio_spu2, "refills started paused"),
            (BG_LINE_CACHE, bg_line_cache, "hits misses bypasses scroll early_hits"),
            (BG_DEPTH, bg_depth, "rows_2bpp rows_4bpp rows_8bpp"),
            (PPU_STAGE, ppu_stage, "sync info off map chr main sub cmath"),
            (VIDEO_COUNTS, video_counts, "rendered skipped"),
            (WRAM_POLL, wram_poll, "iterations"),
            (VBLANK_POLL, vblank_poll, "iterations"),
            (CPU_SPANS, cpu_spans, "move_bytes apu_reads"),
            (GSU_MOTION, gsu_motion, "direction frames slow max_ticks core_ticks gsu_ticks ppu_ticks retired outside fills source_end"),
            (GSU_SYNC, gsu_sync, "active_calls idle_calls batch_calls active_ticks idle_ticks batch_ticks"),
            (GSU_BLOCK, gsu_block, "enabled runs retired"),
            (GSU_KERNELS, gsu_kernels, "store_runs store_retired plot_runs plot_retired"),
            (GSU_JIT, gsu_jit, "enabled runs retired compiled"),
            (GSU_DISPATCH, gsu_dispatch, "fused fused_slow_fetch outside_fetch line_fills"),
            (PPU_MODES, ppu_modes, "m0 m1 m2 m3 m4 m5 m6 m7")):
            match = pattern.search(line)
            if match:
                record = dict(zip(keys.split(), map(int, match.groups())))
                record["wall_timestamp"] = t
                if bucket is gs_stage or bucket is gs_pixels:
                    record["frame"] = None
                    gs_pending.append(record)
                else:
                    record["frame"] = core[-1]["frame"] if core else None
                if bucket is frames:
                    record["guest_work_ms"] = record["avg_work"] * 1000 / CLOCK_HZ
                    record["guest_loop_ms"] = record["loop"] * 1000 / CLOCK_HZ
                if bucket is cadence and record["avg"]:
                    record["guest_display_fps"] = CLOCK_HZ / record["avg"]
                    record["guest_interval_ms"] = record["avg"] * 1000 / CLOCK_HZ
                bucket.append(record)
                break
    rom = re.findall(r"\[rom\] file='([^']+)' bytes=(\d+) crc32=([0-9a-fA-F]+) title='([^']+)'", log)
    return {"boot": "MainLoopInit OK" in log, "rom": [dict(file=f, size=int(n), crc32=c, title=t) for f,n,c,t in rom],
            "frames": frames, "core": core, "perf": perf, "audio": audio, "queue": queue, "rpc": rpc, "cadence": cadence,
            "core_states": states, "cpu_detail": cpu_detail, "apu_detail": apu_detail,
            "apu_ports": apu_ports, "audio_rate": audio_rate, "audio_spu2": audio_spu2, "audio_pcm": audio_pcm, "bg_line_cache": bg_line_cache,
            "bg_depth": bg_depth, "ppu_stage": ppu_stage, "video_counts": video_counts,
            "gs_stage": gs_stage, "gs_pixels": gs_pixels, "gs_mmi": gs_mmi,
            "cpu_split": cpu_split, "wram_poll": wram_poll, "vblank_poll": vblank_poll,
            "cpu_spans": cpu_spans, "cpu_apu": cpu_apu, "ppu_modes": ppu_modes,
            "gsu_motion": gsu_motion, "gsu_windows": summarize_gsu_motion(gsu_motion),
            "gsu_sync": gsu_sync, "gsu_block": gsu_block, "gsu_kernels": gsu_kernels,
            "gsu_jit": gsu_jit, "gsu_dispatch": gsu_dispatch}

def dominant(rgb):
    """Return a color only for a large, strongly saturated uniform field."""
    count = len(rgb) // 3
    if not count:
        return None
    colors = [0, 0, 0]
    for r,g,b in zip(rgb[0::3], rgb[1::3], rgb[2::3]):
        if r > 80 and r > 2*g and r > 2*b: colors[0] += 1
        if g > 80 and g > 2*r and g > 2*b: colors[1] += 1
        if b > 80 and b > 2*r and b > 2*g: colors[2] += 1
    best = max(range(3), key=colors.__getitem__)
    return ("red", "green", "blue")[best] if colors[best] >= count * .70 else None

def sample_screen():
    # Crop around the center of the 800x600 virtual display, excluding
    # the transient PCSX2 overlay and the desktop outside the GS surface.
    rgb = subprocess.check_output(["import", "-window", "root", "-crop",
                                  "320x200+160+220", "+repage", "-resize",
                                  "32x20!", "-depth", "8", "rgb:-"], timeout=5)
    return dominant(rgb), hashlib.sha256(rgb).hexdigest()

def parse_events(entries, duration):
    """Parse relative host-time pad actions; never send arbitrary keysyms."""
    events = []
    for entry in entries:
        fields = entry.split(":")
        if len(fields) not in (2, 3):
            raise ValueError("expected seconds:key[:hold]")
        at, key = float(fields[0]), fields[1]
        hold = float(fields[2]) if len(fields)==3 else .12
        if (not math.isfinite(at) or not math.isfinite(hold)
                or at < 0 or at + hold >= duration or key not in PAD_KEYS
                or not .05 <= hold <= 5 or (events and at < events[-1]["at"]+events[-1]["hold"]+.5)):
            raise ValueError("invalid, overlapping or out-of-range pad action")
        events.append({"at": at, "key": key, "hold": hold})
    if len(events) > 256:
        raise ValueError("too many pad actions")
    return events

def press(key, hold=.12):
    subprocess.run([sys.executable, str(ASSETS/"x11-pad.py"), key, str(hold)],
                   check=True, timeout=8)
    time.sleep(.35)

def stop(proc):
    # Only terminate the subprocess group created by this run.
    if proc.poll() is not None:
        return
    os.killpg(proc.pid, signal.SIGTERM)
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        os.killpg(proc.pid, signal.SIGKILL)
        proc.wait()

def read_log(path):
    return path.read_text(errors="replace") if path.is_file() else ""

def linear_rom_identity(path):
    # SNRom uses the remainder modulo 8 KiB to recognize a 512-byte
    # copier header. State identity is the guest ROM, not its file wrapper.
    data = path.read_bytes()
    if len(data) & 0x1fff == 512:
        data = data[512:]
    return binascii.crc32(data), len(data)


def validated_checkpoint(checkpoint, rom_crc, rom_size):
    state = checkpoint.read_bytes()
    if len(state) < 64 or state[:8] != b"SNRSTATE":
        raise ValueError("invalid checkpoint signature")
    version, header_size, payload_size, _, crc, size, _, slot = struct.unpack_from("<8I", state, 8)
    if version != 1 or header_size != 64 or payload_size != len(state) - 64:
        raise ValueError("invalid checkpoint header or payload size")
    if crc != rom_crc or size != rom_size:
        raise ValueError("checkpoint belongs to a different ROM")
    if slot != 0:
        raise ValueError("checkpoint must be slot 1")
    return state

def inject_hostfs_checkpoint(guest, checkpoint, rom_crc, rom_size):
    """Use the current Revive HostFS save target, avoiding a card template.
    Guest is an empty private per-run directory, never the caller's library.
    The regular frontend reads state.cfg and loads bank A through its
    ordinary quick-load path; no ROM-specific code or emulator savestate.
    """
    state = validated_checkpoint(checkpoint, rom_crc, rom_size)
    directory = guest / "SNESticle"
    (directory / "SNES").mkdir(parents=True, exist_ok=False)
    (directory / "NES").mkdir()
    # SNRSCFG1 version 2, 32 bytes, HOSTFS=5, zero-based slot 0.
    (directory / "state.cfg").write_bytes(
        b"SNRSCFG1" + struct.pack("<6I", 2, 32, 5, 0, 0, 0))
    (directory / "SNES/000-workload.s1a").write_bytes(state)

def inject_checkpoint(card, template, checkpoint, rom_crc, rom_size):
    """Copy a private PCSX2 folder-memory-card template into the sandbox.

    The raw folder filename sanitizes a colon; the PS2 directory entry
    must retain the original colon and correct file length in its metadata.
    """
    state = validated_checkpoint(checkpoint, rom_crc, rom_size)
    name = "host_000-workload.s1a"
    relative = Path("SNESticle/SNES")
    metadata_path = relative / "_pcsx2_meta" / name
    metadata = bytearray((template / metadata_path).read_bytes())
    if len(metadata) != 512 or metadata[64:85] != b"host:000-workload.s1a":
        raise ValueError("template must contain a native quicksave for host:000-workload")
    if not (template / "_pcsx2_superblock").is_file():
        raise ValueError("not a PCSX2 folder memory card")
    struct.pack_into("<I", metadata, 4, len(state))
    shutil.copytree(template, card)
    (card / relative / name).write_bytes(state)
    (card / metadata_path).write_bytes(metadata)


# PCSX2 2.8.2 accepts Disabled, not None. The larger host-only buffer
# reduces SDL disk callback starvation in a busy virtual-display capture.
# Neither setting changes the PS2 guest's RF-AUDS2 queue or CPU clock.
PCM_CAPTURE_SYNC = "Disabled"
PCM_CAPTURE_BUFFER_MS = 150

def configure_pcm_capture(ini):
    return ini.replace("Backend = Null",
        f"Backend = SDL\nSyncMode = {PCM_CAPTURE_SYNC}\nBufferMS = {PCM_CAPTURE_BUFFER_MS}")

def run_one(args, variant, out):
    out.mkdir(mode=0o700)
    # BIOS, memory cards and ROM copies never enter the result directory,
    # even if launching PCSX2 raises or an interrupted run is cleaned up.
    with tempfile.TemporaryDirectory(prefix="snesticle-pcsx2-") as temp:
        return _run_one(args, variant, out, Path(temp))

def _run_one(args, variant, out, scratch):
    data = scratch / "data" / "PCSX2"
    (data / "bios").mkdir(parents=True)
    (data / "inis").mkdir()
    guest = scratch / "guest"
    guest.mkdir()
    elf = args.builds / VARIANTS[variant]
    boot = guest / ("SNESticle.elf" if args.checkpoint else elf.name)
    shutil.copyfile(elf, boot)
    rom = guest / ("000-workload" + args.rom.suffix.lower())
    shutil.copyfile(args.rom, rom)
    rom_crc, rom_size = linear_rom_identity(rom)
    expected_crc = f"{rom_crc:08X}"
    shutil.copyfile(args.ps2_bios, data/"bios"/"lab-bios.bin")
    ini = (ASSETS / "PCSX2.ini").read_text()
    if args.checkpoint:
        if args.card_template:
            inject_checkpoint(data/"memcards"/"Mcd001.ps2", args.card_template,
                              args.checkpoint, rom_crc, rom_size)
            ini = ini.replace("[EmuCore]", "[EmuCore]\nMcdFolderAutoManage = false")
            ini = ini.replace("[UI]", "[UI]\nMcdFolderAutoManage = false")
            ini += "\n[MemoryCards]\nSlot1_Enable = true\nSlot1_Filename = Mcd001.ps2\nMcdFolderAutoManage = false\n"
        else:
            inject_hostfs_checkpoint(guest, args.checkpoint, rom_crc, rom_size)
        # Quick-load uses L2 + Circle, as two distinct pad buttons.
    # Normal timing runs keep Null output. PCM capture is a separate,
    # private signal-quality experiment with SDL's file-backed audio driver.
    env = dict(os.environ)
    if args.capture_pcm:
        ini = configure_pcm_capture(ini)
        env.update(SDL_AUDIO_DRIVER="disk", SDL_AUDIODRIVER="disk",
                   SDL_AUDIO_DISK_OUTPUT_FILE=str(out.resolve()/"spu2.raw"))
    (data/"inis"/"PCSX2.ini").write_text(ini)
    log = out / "emulog.txt"
    cmd = [str(args.pcsx2), "-nogui", "-batch", "-nofullscreen",
           "-fastboot", "-datapath", str(data.parent), "-logfile",
           str(log), "-elf", str(boot)]
    result = {"variant": variant, "elf_sha256": sha(elf), "rom_sha256": sha(rom),
              "status": "not-started", "workload": "external",
              "heartbeat": [], "distinct_screen_samples": 0, "rom_crc32": expected_crc,
              "checkpoint_sha256": sha(args.checkpoint) if args.checkpoint else None,
              "input_events": [], "screen_observations": [], "longest_static_sample_seconds": 0.0,
              "pcm_capture_sync": PCM_CAPTURE_SYNC if args.capture_pcm else None,
              "pcm_capture_buffer_ms": PCM_CAPTURE_BUFFER_MS if args.capture_pcm else None}
    with (out/"stdout.txt").open("wb") as stdout:
        proc = subprocess.Popen(cmd, cwd=guest, stdout=stdout, stderr=subprocess.STDOUT,
                                env=env, start_new_session=True)
        begin = time.monotonic()
        try:
            # Both current variants emit boot markers; Release has no frame diagnostics.
            # Wait for the controller bind and a conservative UI settling time.
            ready = False
            while time.monotonic() - begin < args.boot_timeout:
                raw = read_log(log)
                if proc.poll() is not None:
                    raise RuntimeError("PCSX2 exited during boot")
                if "MainLoopInit OK" in raw:
                    time.sleep(2.1); ready = True; break
                if variant == "release" and "Pad: DS2 Config Finished" in raw:
                    time.sleep(5); ready = True; break
                time.sleep(.2)
            if not ready:
                raise RuntimeError("boot timeout")
            # Fresh cards/settings: cdfs: first, host: second; the
            # supplied ROM is sorted before either SNESticle ELF.
            press("Down"); press("k")
            time.sleep(1.2)
            # HostFS saves introduce a directory sorted before the workload.
            if args.checkpoint and not args.card_template:
                press("Down")
            press("k")
            start = time.monotonic()
            screens = set()
            pending = list(args.input_events)
            next_snapshot = 0.0
            last_hash = None
            same_since = 0.0
            while time.monotonic()-start < args.seconds:
                if proc.poll() is not None:
                    raise RuntimeError("PCSX2 exited during guest run")
                elapsed = time.monotonic()-start
                while pending and elapsed >= pending[0]["at"]:
                    event = pending.pop(0)
                    press(event["key"], event["hold"])
                    result["input_events"].append({**event, "observed_at": round(elapsed, 3)})
                    elapsed = time.monotonic()-start
                _, screen_hash = sample_screen()
                elapsed = time.monotonic()-start
                screens.add(screen_hash)
                if screen_hash != last_hash:
                    same_since = elapsed
                    last_hash = screen_hash
                else:
                    result["longest_static_sample_seconds"] = max(
                        result["longest_static_sample_seconds"], round(elapsed-same_since, 3))
                if elapsed >= next_snapshot:
                    result["screen_observations"].append({"seconds": round(elapsed, 3),
                                                         "sample_sha256": screen_hash})
                    if args.capture_periodic:
                        subprocess.run(["import", "-window", "root",
                                        str(out/f"screen-{len(result['screen_observations']):04d}.png")],
                                       check=True, timeout=5)
                    next_snapshot = (math.floor(elapsed/args.snapshot_every)+1)*args.snapshot_every
                time.sleep(.13)
            result["distinct_screen_samples"] = len(screens)
            if args.capture:
                subprocess.run(["import", "-window", "root", str(out/"last-screen.png")],
                               check=True, timeout=5)
            result["status"] = "observed-only"
        except (RuntimeError, subprocess.SubprocessError) as exc:
            result.update(status="error", error=str(exc))
        finally:
            stop(proc)
    if args.capture_pcm:
        pcm = out/"spu2.raw"
        size = pcm.stat().st_size if pcm.is_file() else 0
        result["pcm_capture_bytes"] = size
        if not size:
            result.update(status="error", error="SDL disk driver did not produce PCM")
    result.update(parse_log(read_log(log)))
    if variant != "release" and result["status"] == "observed-only":
        if not any(r["crc32"].upper() == expected_crc for r in result["rom"]):
            result["status"] = "wrong-rom"
        elif len(result["core"]) >= args.min_windows and len(result["audio"]) >= args.min_windows:
            result["status"] = "observed-frame-progress"
    (out/"result.json").write_text(json.dumps(result, indent=2)+"\n")
    return result

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--pcsx2", type=Path, required=True)
    p.add_argument("--ps2-bios", type=Path, required=True)
    p.add_argument("--builds", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--variants", nargs="+", choices=VARIANTS, default=list(VARIANTS))
    p.add_argument("--rom", type=Path, required=True, help="Private user-supplied SNES ROM")
    p.add_argument("--checkpoint", type=Path, help="Private SNRSTATE slot-1 checkpoint matching --rom")
    p.add_argument("--card-template", type=Path, help="Optional legacy folder card template; otherwise use Revive HostFS")
    p.add_argument("--capture", action="store_true", help="Keep the final virtual screen in the private result folder")
    p.add_argument("--capture-pcm", action="store_true",
                   help="Save private raw SDL/SPU2 output; not for timing comparisons")
    p.add_argument("--capture-periodic", action="store_true", help="Keep periodic virtual screens privately")
    p.add_argument("--snapshot-every", type=float, default=5, help="Screen hash observation interval in host seconds")
    p.add_argument("--events", nargs="*", default=[], metavar="SECONDS:KEY[:HOLD]", help="Schedule normal pad actions after ROM launch")
    p.add_argument("--seconds", type=float, default=16)
    p.add_argument("--min-windows", type=int, default=2)
    p.add_argument("--boot-timeout", type=float, default=40)
    args = p.parse_args()
    for field in ("pcsx2", "ps2_bios", "builds", "out"):
        setattr(args, field, getattr(args, field).resolve())
    if os.environ.get("SNES_ISOLATED_DISPLAY") != "1" or not os.environ.get("DISPLAY"):
        p.error("run inside a dedicated Xvfb session; see docs/PS2-PCSX2-LAB.md")
    if not args.ps2_bios.is_file() or args.ps2_bios.stat().st_size != 4194304:
        p.error("supply your own 4 MiB PS2 BIOS dump")
    if args.rom:
        args.rom = args.rom.resolve()
        if (not args.rom.is_file() or args.rom.suffix.lower() not in (".sfc", ".smc")
                or not 32768 <= args.rom.stat().st_size <= 16*1024*1024):
            p.error("provide a local SNES .sfc/.smc ROM (32 KiB–16 MiB)")
    if args.card_template and not args.checkpoint:
        p.error("--card-template requires --checkpoint")
    if args.checkpoint:
        args.checkpoint = args.checkpoint.resolve()
        if args.card_template:
            args.card_template = args.card_template.resolve()
            if not args.card_template.is_dir():
                p.error("card template must be a local folder memory card")
        if not args.rom or not args.checkpoint.is_file():
            p.error("checkpoint mode requires a local ROM and state file")
        if not args.events:
            args.events = ["6:1+l:0.5"]  # L2+Circle: load slot 1
    if not math.isfinite(args.seconds) or not math.isfinite(args.snapshot_every) or not 1 <= args.snapshot_every <= 300:
        p.error("finite duration and snapshot interval of 1–300 seconds required")
    try:
        args.input_events = parse_events(args.events, args.seconds)
    except ValueError as exc:
        p.error(str(exc))
    if args.seconds < 5 or args.min_windows < 1 or len(set(args.variants)) != len(args.variants):
        p.error("invalid duration, diagnostic minimum or repeated variants")
    for v in args.variants:
        if not (args.builds/VARIANTS[v]).is_file():
            p.error(f"missing {VARIANTS[v]}")
    args.out.mkdir(parents=True, exist_ok=False, mode=0o700)
    reports = []
    for v in args.variants:
        r = run_one(args, v, args.out/v)
        reports.append(r)
        print(f"{v}: {r['status']}; windows={len(r['frames'])}; audio={len(r['audio'])}", flush=True)
    (args.out/"summary.json").write_text(json.dumps(reports, indent=2)+"\n")
    return 0 if all(r["status"] in ("observed-only", "observed-frame-progress")
                    for r in reports) else 1

if __name__ == "__main__":
    sys.exit(main())

