#!/usr/bin/env python3
"""Compare two private PCSX2 lab summaries on common guest frame windows.

State matches are sampled checkpoints, not full guest-state equivalence.
Output contains aggregate counts/timings only, no ROM identity, paths,
BIOS, input script, register contents, screenshots or raw logs.
"""
import argparse
import json
import statistics
from pathlib import Path


def by_frame(result, key):
    records = {}
    for record in result.get(key, []):
        frame = record.get("frame")
        if frame is None:
            continue
        if frame in records:
            raise ValueError(f"duplicate frame {frame} in {key}")
        records[frame] = record
    return records


def checkpoint(record):
    return {k: v for k, v in record.items() if k != "wall_timestamp"}


def events(result):
    return [{k: v for k, v in event.items() if k != "observed_at"}
            for event in result.get("input_events", [])]


def medians(a, b, windows, key):
    pairs = [(a[f][key], b[f][key]) for f in windows
             if f in a and f in b and key in a[f] and key in b[f]]
    if not pairs:
        return None
    old, new = map(statistics.median, zip(*pairs))
    return {"windows": len(pairs), "baseline": old, "candidate": new,
            "delta_pct": round(100 * (new-old) / old, 3) if old else None}


def compare(base, candidate, first_frame=240, last_frame=None):
    for key in ("variant", "rom_sha256", "workload"):
        if not base.get(key) or base.get(key) != candidate.get(key):
            raise ValueError(f"missing or different {key}")
    if base.get("checkpoint_sha256") != candidate.get("checkpoint_sha256"):
        raise ValueError("different scene checkpoints")
    if any(r.get("status") not in ("pass", "observed-frame-progress") for r in (base,candidate)):
        raise ValueError("both results must have completed diagnostic observations")
    if events(base) != events(candidate):
        raise ValueError("executed input schedules differ")
    a, b = by_frame(base, "core"), by_frame(candidate, "core")
    common = sorted(f for f in a.keys() & b.keys()
                    if f >= first_frame and (last_frame is None or f <= last_frame))
    if not common:
        raise ValueError("no comparable diagnostic windows")
    # Require both video region and cycle budget to match, in every paired window.
    for f in common:
        if any(a[f].get(k) != b[f].get(k) for k in ("video", "budget", "host_target")):
            raise ValueError(f"guest region or budget differs at frame {f}")
    state_keys = ("core_states", "cpu_detail", "apu_detail", "apu_ports")
    states = [(by_frame(base,k), by_frame(candidate,k)) for k in state_keys]
    matched, different, unavailable = [], [], []
    for f in common:
        if not all(f in x and f in y for x, y in states[:1]):
            unavailable.append(f)
        elif any((f in x) != (f in y) or (f in x and checkpoint(x[f]) != checkpoint(y[f]))
                 for x, y in states):
            different.append(f)
        else:
            matched.append(f)
    out = {"variant": base["variant"], "common_frames": common,
           "sampled_state_match_frames": matched, "sampled_state_differ_frames": different,
           "sampled_state_unavailable_frames": unavailable,
           "same_input_schedule": True, "wall_timed_input": bool(events(base)),
           "metrics_common": {}, "metrics_state_matched": {}}
    for key, field in (("core","core_ms"), ("cadence","guest_display_fps"),
                       ("gs_stage","copy_cycles"), ("cpu_split","cpu_ms"),
                       ("cpu_split","cpu_no_sync_ms")):
        left, right = by_frame(base,key), by_frame(candidate,key)
        for name, windows in (("metrics_common", common),("metrics_state_matched",matched)):
            out[name][field] = medians(left,right,windows,field)
    # GSU native totals are comparable only at the same source window
    # with equal retirement counts and sampled CPU/APU checkpoint.
    left, right = by_frame(base, "gsu_windows"), by_frame(candidate, "gsu_windows")
    gsu_common = [f for f in common if f in left and f in right]
    gsu_matched = [f for f in matched if f in left and f in right and
                   all(left[f][k] == right[f][k] for k in
                       ("source_end", "frames", "retired"))]
    out["gsu_workload_matched_frames"] = gsu_matched
    out["metrics_gsu_workload_matched"] = {}
    for field in ("gsu_ms", "non_gsu_ms", "ppu_ms", "retired_per_frame"):
        out["metrics_common"][field] = medians(left, right, gsu_common, field)
        out["metrics_gsu_workload_matched"][field] = medians(left, right, gsu_matched, field)
    for key, field in (("gs_pixels","mismatch"),("gs_pixels","samples"),("video_counts","skipped")):
        left, right = by_frame(base,key), by_frame(candidate,key)
        frames = [f for f in common if f in left and f in right and field in left[f] and field in right[f]]
        out[field] = ({"windows":len(frames),"baseline":sum(left[f][field] for f in frames),
                       "candidate":sum(right[f][field] for f in frames)} if frames else None)
    # Old logs need not have the new VBlank metric. Do not turn missing
    # instrumentation into a fake zero. Report each side's sampled sum.
    out["poll_iterations"] = {}
    for name in ("wram_poll", "vblank_poll"):
        out["poll_iterations"][name] = {}
        for label, result in (("baseline",base),("candidate",candidate)):
            rows = by_frame(result,name)
            values = [rows[f]["iterations"] for f in common if f in rows]
            out["poll_iterations"][name][label] = {"windows":len(values),"iterations":sum(values)} if values else None
    left, right = by_frame(base,"audio"), by_frame(candidate,"audio")
    ending = [f for f in common if f in left and f in right]
    out["audio_end"] = None
    if ending:
        f = ending[-1]
        out["audio_end"] = {"frame":f}
        for k in ("underruns","silent","backpressure","missed_refills"):
            if k in left[f] and k in right[f]:
                out["audio_end"][k] = {"baseline":left[f][k],"candidate":right[f][k]}
    return out


def load_variant(path, variant):
    results = [r for r in json.loads(Path(path).read_text()) if r.get("variant") == variant]
    if len(results) != 1:
        raise ValueError(f"expected exactly one {variant} result")
    return results[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("baseline", type=Path)
    p.add_argument("candidate", type=Path)
    p.add_argument("--variant", choices=("diag1","diag2"), default="diag1")
    p.add_argument("--first-frame", type=int, default=240)
    p.add_argument("--last-frame", type=int)
    args = p.parse_args()
    try:
        result = compare(load_variant(args.baseline,args.variant),load_variant(args.candidate,args.variant),
                         args.first_frame,args.last_frame)
    except (ValueError,KeyError,TypeError) as exc:
        p.error(str(exc))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()

