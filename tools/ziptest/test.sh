#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
crc=$(python3 - "$work" <<'PY'
import gzip, pathlib, random, struct, sys, zipfile, zlib
p = pathlib.Path(sys.argv[1])
r = random.Random(892407)
data = r.randbytes(1024 * 1024)
for name, method in (("deflated.zip", zipfile.ZIP_DEFLATED), ("stored.zip", zipfile.ZIP_STORED)):
    with zipfile.ZipFile(p / name, "w", compression=method) as z:
        z.writestr("ignored.txt", r.randbytes(128 * 1024))
        z.writestr("folder/", b"")
        z.writestr("empty.sfc", b"")
        z.writestr("folder/game.sfc", data)
with zipfile.ZipFile(p / "no-match.zip", "w") as z:
    z.writestr("readme.txt", data)
with zipfile.ZipFile(p / "large.zip", "w", compression=zipfile.ZIP_DEFLATED) as z:
    z.writestr("big.sfc", data + b"x")
with zipfile.ZipFile(p / "bad-crc.zip", "w", compression=zipfile.ZIP_STORED) as z:
    z.writestr("game.sfc", data)
b = bytearray((p / "bad-crc.zip").read_bytes())
name_len, extra_len = struct.unpack_from("<HH", b, 26)
b[30 + name_len + extra_len + 5] ^= 1
(p / "bad-crc.zip").write_bytes(b)
(p / "bad.zip").write_bytes(b"not a ZIP" * 8)
(p / "game.sfc.gz").write_bytes(gzip.compress(data))
print(f"{zlib.crc32(data):08x}")
PY
)
miniz=src/third_party/miniz
${CC:-cc} -O2 -Wall -Wextra -Itools/ziptest/include -Isrc/common/io -I"$miniz" \
    -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_WRITING_APIS \
    tools/ziptest/zip_test.c src/common/io/miniz_compat.c \
    "$miniz/miniz.c" "$miniz/miniz_tinfl.c" "$miniz/miniz_tdef.c" "$miniz/miniz_zip.c" \
    -Wl,--wrap=malloc -Wl,--wrap=realloc -o "$work/ziptest"
"$work/ziptest" "$work/deflated.zip" "$work/stored.zip" "$work/no-match.zip" \
    "$work/large.zip" "$work/bad-crc.zip" "$work/bad.zip" "$work/game.sfc.gz" "$crc" "$@"
