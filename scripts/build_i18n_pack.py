#!/usr/bin/env python3
"""Generate packed single-file binary i18n pools (canopus_i18n.bin) from manager/ui/canopus_i18n.c."""

from __future__ import annotations

import argparse
import pathlib
import re
import struct

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC = ROOT / "manager/ui/canopus_i18n.c"
HDR = ROOT / "manager/ui/canopus_i18n.h"

PACK_MAGIC = 0x38314943  # "CI18"
LOCALES = (
    (1, "en"),  # CANOPUS_LOCALE_EN_US
    (2, "zh"),  # CANOPUS_LOCALE_ZH_CN
    (3, "tw"),  # CANOPUS_LOCALE_ZH_TW
    (4, "ja"),  # CANOPUS_LOCALE_JA_JP
)

DEFAULT_TARGETS = (
    ROOT / "watchfaces/canopus-installer/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-9/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-9-pro/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-10/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-10-pro/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/xiaomi-band-11/canopus_i18n.bin",
    ROOT / "watchfaces/canopus-installer-prod/redmi-watch/canopus_i18n.bin",
)

ROW_RE = re.compile(
    r'X\(\s*([A-Z0-9_]+)\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*\)'
)


def parse_header_device_ids() -> list[str]:
    text = HDR.read_text(encoding="utf-8")
    body = text.split("enum canopus_str_id {", 1)[1].split("CANOPUS_STR_DEVICE_COUNT", 1)[0]
    ids: list[str] = []
    for line in body.splitlines():
        line = line.split("/*", 1)[0].strip()
        if not line:
            continue
        name = line.split("=", 1)[0].rstrip(",").strip()
        if name.startswith("CANOPUS_STR_"):
            ids.append(name)
    return ids


def build_pack_bytes() -> bytes:
    src = SRC.read_text(encoding="utf-8")
    dev_block = src.split("CANOPUS_I18N_DEVICE_LIST(X)", 1)[1].split("#ifdef CANOPUS_HOST", 1)[0]
    rows = ROW_RE.findall(dev_block)
    hdr_ids = parse_header_device_ids()
    row_ids = [r[0] for r in rows]
    if row_ids != hdr_ids:
        raise ValueError(f"enum/string table mismatch: {len(row_ids)} rows vs {len(hdr_ids)} header ids")

    pools: list[bytes] = []
    for idx, (_loc_id, _tag) in enumerate(LOCALES, start=1):
        pool = b"".join(r[idx].encode("utf-8") + b"\x00" for r in rows)
        if len(pool) > 65535:
            raise ValueError(f"language pool {_tag} ({len(pool)} bytes) exceeds CI18 16-bit offset limit")
        pools.append(pool)

    header_size = 12 + len(LOCALES) * 12
    offset = header_size
    index = bytearray()
    for (loc_id, _tag), pool in zip(LOCALES, pools):
        index += struct.pack("<III", loc_id, offset, len(pool))
        offset += len(pool)

    header = struct.pack("<III", PACK_MAGIC, len(rows), len(LOCALES))
    return header + bytes(index) + b"".join(pools)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true", help="Verify existing pack files match source")
    args = parser.parse_args()

    payload = build_pack_bytes()
    if args.check:
        stale = [p for p in DEFAULT_TARGETS if not p.exists() or p.read_bytes() != payload]
        if stale:
            print("Stale canopus_i18n.bin:", ", ".join(str(p.relative_to(ROOT)) for p in stale))
            return 1
        print(f"canopus_i18n.bin up to date ({len(payload)} bytes)")
        return 0

    for out in DEFAULT_TARGETS:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(payload)
    print(f"Generated canopus_i18n.bin ({len(payload)} bytes) for {len(DEFAULT_TARGETS)} targets")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
