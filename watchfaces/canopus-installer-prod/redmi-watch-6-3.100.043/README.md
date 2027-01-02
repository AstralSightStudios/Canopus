# REDMI Watch 6 P65 3.100.043 — experimental native installer

Build from the repository root with the host CLI, ARM Clang/LLD, Python 3.11+, Pillow, DejaVu Sans Bold and luac/lua:

```sh
cargo build --locked -p canopus-cli
CANOPUS_TARGET=redmi-watch-6-3.100.043 sh scripts/build_canopus_supervisor.sh
python3 scripts/package_rw6_043_manager.py /tmp/rw6-043.bin
python3 scripts/verify_rw6_043_manager.py /tmp/rw6-043.bin
```

This target uses `src/main.lua` and `src/insmod.lua` here, with a separate staging directory under `watchfaces/canopus-installer/build/redmi-watch-6-3.100.043/face`. Do not package the `redmi-watch` family directory for .043. Bundled ELF/profile file names include the package resource tag (derived from `FACE_VERSION`) so a watchface update cannot reuse an older ELF with the same name. The original .031 source, tests, and `scripts/emu/rw6_smoke.py` are unchanged from upstream. For .043 use `python3 scripts/emu/rw6_043_smoke.py --ota <full-OTA>` with Mirage and the AstroBox bridge.

The offline verifier uses mock device I/O. A passing check is not a device test. If startup fails, distinguish a version read failure, numeric firmware mismatch, CNS1 resource/profile error, and a missing or damaged ELF. Never substitute another firmware's Supervisor.

P65 .043 uses `-Oz` by default. Manager page trees are allocated per live page and released at destruction; child ELF bookkeeping is allocated per loaded module. The diagnostic ring retains 16 entries. This reduces the idle image footprint, not the MPU lease count. The installer retains the original wide ARGB8888 status images and preview.
