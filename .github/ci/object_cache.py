#!/usr/bin/env python3
"""Reuse verified PS2 object/dependency pairs across clean CI checkouts.

GCC's .d files describe actual includes. Do not trust archived mtimes:
validate bytes first, then make the restored objects newer than the checkout.
Generated inputs, assembly (including possible assembler-only includes), and
timestamped objects are intentionally rebuilt. Make still checks its complete
compile-mode stamp before linking. No final ELF or private assets are cached.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

VERSION = 1
STAMP = Path(".meta/compile-mode.txt")
VOLATILE = {
    "platform/ps2/system/mainloop_init.o",
    "platform/ps2/system/mainloop_menu_runtime.o",
    "modules/audio/audio_log.o",  # unique build identity, not reusable across revisions
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity(root, build, sdk):
    # New/removed files may change header lookup or __has_include even when
    # the old dependency list did not mention them.
    tracked = subprocess.check_output(["git", "ls-files", "-z"], cwd=root)
    names = sorted(os.fsdecode(p) for p in tracked.split(b"\0") if p)
    h = hashlib.sha256()
    for name in names:
        if name.startswith("src/"):
            h.update(os.fsencode(name) + b"\0")
        if (name == "Makefile" or name.endswith(".mk") or
                name in (".github/ci/build-variant.sh", ".github/ci/object_cache.py")):
            h.update(os.fsencode(name) + b"\0" + digest(root / name).encode())
    # -MMD excludes compiler system headers; fingerprint the actual toolchain
    # (including compiler internal headers and SDK), not just a version label.
    for directory in (sdk / "ee", sdk / "ps2sdk", sdk / "gsKit"):
        if not directory.is_dir():
            raise ValueError(f"missing toolchain directory: {directory}")
        for path in sorted(directory.rglob("*")):
            if path.is_symlink():
                h.update(os.fsencode(str(path.relative_to(sdk))) + b"\0")
                h.update(os.fsencode(os.readlink(path)) + b"\0")
            if path.is_file():
                h.update(os.fsencode(str(path.relative_to(sdk))) + b"\0")
                h.update(digest(path).encode())
    for key in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH",
                "GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH",
                "SOURCE_DATE_EPOCH", "EE_CC", "EE_CXX", "PS2SDK", "GSKIT"):
        h.update(key.encode() + b"=" + os.fsencode(os.environ.get(key, "")) + b"\0")
    return {"version": VERSION, "root": str(root), "build": str(build),
            "sdk": str(sdk), "identity": h.hexdigest()}


def inputs(dep, obj, root, build, sdk):
    # GCC -MMD -MP: first logical rule has the object and all prerequisites;
    # remaining generated phony rules are not prerequisites of the object.
    rule = dep.read_text().replace("\\\n", " ").splitlines()[0]
    target, sep, rest = rule.partition(":")
    if not sep or (root / target).resolve() != obj:
        raise ValueError("unexpected dependency target")
    if any(c in rest for c in "\\#$:"):
        raise ValueError("unsupported escaped/multiple dependency rules")
    words = rest.split()
    if not words or Path(words[0]).suffix not in (".c", ".cpp"):
        raise ValueError("not a C/C++ translation unit")
    paths = {}
    for word in words:
        path = (root / word).resolve()
        # Never cache objects generated from non-checkout/non-SDK inputs.
        # The embedded IRX and icon headers are generated anew in each run.
        if path.is_relative_to(build) or not (
                path.is_relative_to(root / "src") or path.is_relative_to(sdk)):
            raise ValueError("generated or external dependency")
        paths[word] = path
    return paths


def files_hash(paths, memo):
    result = {}
    for name, path in paths.items():
        if path not in memo:
            memo[path] = digest(path)
        result[name] = memo[path]
    return result


def save(root, build, sdk, cache):
    manifest = identity(root, build, sdk)
    stamp = build / STAMP
    manifest["stamp"] = digest(stamp)
    manifest["objects"] = {}
    # Stage only the manifest (including config hash) and verified pairs.
    pending = cache.with_name(cache.name + ".new")
    shutil.rmtree(pending, ignore_errors=True)
    pending.mkdir(parents=True)
    memo = {}
    for obj in sorted(build.rglob("*.o")):
        name = obj.relative_to(build).as_posix()
        if name in VOLATILE:
            continue
        dep = obj.with_suffix(".d")
        try:
            dependencies = files_hash(inputs(dep, obj, root, build, sdk), memo)
            entry = {"object": digest(obj), "dep": digest(dep), "inputs": dependencies}
        except (OSError, ValueError, IndexError):
            continue
        (pending / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(obj, pending / name)
        shutil.copy2(dep, (pending / name).with_suffix(".d"))
        manifest["objects"][name] = entry
    (pending / "manifest.json").write_text(json.dumps(manifest, sort_keys=True))
    shutil.rmtree(cache, ignore_errors=True)
    pending.rename(cache)
    print(f"[object-cache] saved {len(manifest['objects'])} C/C++ objects")


def restore(root, build, sdk, cache):
    try:
        manifest = json.loads((cache / "manifest.json").read_text())
        current = identity(root, build, sdk)
        if any(manifest.get(k) != v for k, v in current.items()):
            print("[object-cache] build rules, paths, source inventory or toolchain changed; cold build")
            return
        if digest(build / STAMP) != manifest["stamp"]:
            print("[object-cache] compile options changed; cold build")
            return
        entries = manifest["objects"]
        if not isinstance(entries, dict):
            raise ValueError("invalid object manifest")
    except (OSError, ValueError, TypeError, KeyError, AttributeError) as exc:
        print(f"[object-cache] no usable snapshot; cold build ({exc})")
        return

    # The current compile-mode stamp was already generated with the exact
    # build flags. Comparing bytes avoids even a same-tick mtime race.
    reused = 0
    memo = {}
    for name, entry in entries.items():
        obj = build / name
        if (name in VOLATILE or obj.suffix != ".o" or
                not obj.resolve().is_relative_to(build) or obj.exists()):
            continue
        cached = cache / name
        dep = cached.with_suffix(".d")
        try:
            if digest(cached) != entry["object"] or digest(dep) != entry["dep"]:
                continue
            if files_hash(inputs(dep, obj, root, build, sdk), memo) != entry["inputs"]:
                continue
        except (OSError, ValueError, TypeError, IndexError, KeyError):
            continue
        obj.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(dep, obj.with_suffix(".d"))
        shutil.copy2(cached, obj)
        os.utime(obj, None)
        reused += 1
    print(f"[object-cache] restored {reused}/{len(entries)} verified objects; "
          f"{len(entries) - reused} invalidated")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("restore", "save"))
    parser.add_argument("build", type=Path)
    parser.add_argument("cache", type=Path)
    args = parser.parse_args()
    root = Path.cwd().resolve()
    build, cache = args.build.resolve(), args.cache.resolve()
    sdk = Path(os.environ["PS2DEV"]).resolve()
    # The cache operation is opt-in and intended only for an empty CI build.
    if args.action == "restore" and any(build.rglob("*.o")):
        raise SystemExit("object-cache restore requires a fresh object directory")
    if cache.is_relative_to(root) or build.is_relative_to(cache) or cache.is_relative_to(build):
        raise SystemExit("object-cache directory must be separate from checkout/build")
    if args.action == "restore":
        restore(root, build, sdk, cache)
    else:
        save(root, build, sdk, cache)


if __name__ == "__main__":
    main()
