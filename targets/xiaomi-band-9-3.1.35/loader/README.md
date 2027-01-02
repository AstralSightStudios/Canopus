# Xiaomi Band 9 3.1.35 loader

**Status: STATIC / BUILD VERIFIED. Device not verified.**

- Image: `vela_ap.bin` from `886b4e357c4d878fbaec25b4482c8839_upd_miwear.watch.n66nfc.bin`
  - SHA-256 `03e838857f68a98688173053c19990571c44a561cbb90d92a7fa798c85a32522`
  - `ota.json` sw_version 3.1.35, `ro.build.version=3.1.35`, build `Oct 10 2026 16:23:30`
- UI family: **LVGL v8**, Manager backend `manager/target/lvgl_v8/canopus_manager_target_lvgl_v8.c`
- Loader: Lua-owned `mw`/`exec` stage0 → stage1 → PIC stage2 → portable ELF32 loader → Supervisor `ET_REL`.
  There is no `insmod` string in this firmware; the stock modlib route does not exist.

## Address port

Every address in this pack was re-anchored inside the 3.1.35 image (see
`evidence/EVID-PORT-3135-001.json`). Nothing is inherited from the 3.1.32 pack:

- 233 / 233 function records anchored uniquely (16-byte anchor window, 24/32-byte
  and LVGL-veneer fallbacks).
- 8 / 14 addressed globals resolved through code literals; the other 6 stay
  restricted and must not be used.
- Loader primitives: `exec_handler 0x0C1CCE18`, `mw_handler 0x0C1CB8F0`,
  `mpu_alloc/configure/release 0x0C522A4C/0x0C5228D4/0x0C522AA4`,
  `mpu_sync 0x0C522882` (verified `DSB SY; ISB SY; BX LR`),
  `kmem_malloc 0x0C16AEF4`, `kmem_free 0x0C16A4A4`,
  `memalign 0x0C16AB7C`, `free 0x0C16A414`,
  `open 0x0C394420`, `read 0x0C3935E6`, `close 0x0C3903DC`,
  `inode_lock/reserve/unlock 0x0C3901D8 / 0x0C4F7D1C / 0x0C390A44`.

## RAM layout

| item | 3.1.35 |
|---|---|
| BSS end | `0x200CB1DC` |
| Kmem heap base | `0x200DB220` |
| stage-0 cave | `0x200D0000` (inside the gap, ~0xB220 below the heap base) |

The 64 KiB gap kept its size; the whole layout moved down by 0x1F8 from 3.1.32.

## Build

```sh
CANOPUS_TARGET=xiaomi-band-9-3.1.35 sh scripts/build_canopus_supervisor.sh
```

Supervisor 129,384 bytes, resident 175,388, verifier PASS (0 undefined, 2419
relocs, 2 ctors); stage1 437 B, stage2 4,716 B.

## History worth remembering

The first Zopus build bound the pack that was *named* 3.1.35 but was really the
3.1.32 AP. Pressing Run on a real 3.1.35 device hard-faulted immediately: every
address pointed into different code. Always check `ota.json` `sw_version` and the
AP's own `build.prop` before touching a target.
