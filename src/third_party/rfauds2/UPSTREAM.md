# RFAuds2 transport snapshot

Source: https://github.com/ReyFxck/RFAuds2/tree/933bf54606d0d39e0dfae5fa32b4638a64b9306d
MIT license, preserved in LICENSE. The public headers, EE client and IOP sources are copied without edits. The resampler/bus mixer is not linked: SNESticle continues using its existing audio conversion and DSP.

The embedded `irx/rfauds2.irx` was compiled from these IOP sources (protocol v2) with GCC 15.2, PS2SDK source rules 4996c6f63d42d2cf5d68dfa2f7bb74b9e3c653f5. SHA-256: 58e4d2c9a7b7129f75ed4b7df388307908e926424886676fbf9880c12fc67bec.

Rebuild with `.github/maintenance/build-rfauds2-irx.sh` after setting PS2DEV, PS2SDK, PS2SDKSRC and PATH to the IOP toolchain. The installed SDK alone may omit the IOP source build rules. The default application build embeds the pinned binary, as it does for its storage drivers; RFAUDS2_IRX_PATH remains overridable. No download happens during a build.

The refill-order regression was fixed upstream and the IRX was obtained from the successful [RF-AUDS2 CI run](https://github.com/ReyFxck/RFAuds2/actions/runs/52062320698/artifacts/17957355260). The protocol remains v2. Host RPC tests cannot certify SPU2/DMA/interrupt behavior on a physical FAT or Slim.