# Bounded ZIP ROM loading

The diag1 capture showed repeated `MINIZ_READ_NO_MEMORY (-1006)` for
Top Gear 3000 from HostFS, while Top Gear 2 loaded afterwards. The old ZIP
reader returned this code only when allocating the complete compressed file
failed. Free heap size/fragmentation and the archive length on the target
were not directly measured.

The ZIP reader now supplies miniz a fileXio seek/read callback and uses one
fixed, aligned 32 KiB buffer for both file I/O and DEFLATE input.
The uncompressed ROM still goes directly into the existing destination.
Only ZIP metadata is allocated by miniz; the central directory is not sorted
because the ROM loader scans entries in order. A large or unusual central
directory can still exhaust the heap, and its error is reported accurately.
Short reads are retried, failed seeks/reads are distinguished from malformed
archives, and every path closes its file descriptor. Stored and deflated
entries retain miniz's size and CRC checks. The HostFS URI fallback, ROM
selection and output buffer bounds are unchanged. GZIP retains its existing
bulk path.

## Validation

Run `bash tools/ziptest/test.sh` to exercise the production loader with host
fileXio stubs, synthetic ZIPs, a 16 KiB maximum heap request, short reads,
HostFS fallback, corrupted data/archives, oversized files, forced allocation
and I/O failures and retry. The regression verifies bytes by CRC, output
bounds and file descriptor cleanup. The optional arguments are a local
cartridge ZIP, expected ROM bytes and hexadecimal CRC32; no ROM is committed.
For the reporter's own cartridge archive the test verified 1,048,576 decoded
bytes, CRC32 A20BE998. The largest ZIP heap request in these fixtures was
226 bytes; the fixed buffer is separate from heap.
Host fileXio stubs do not measure actual PS2 IOP/HostFS throughput or prove
physical-console compatibility. Re-test launch and repeated game switches
on target, especially from host:, USB and HDD.
