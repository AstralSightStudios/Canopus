#!/usr/bin/env python3
"""Stage only P65 3.100.043; never read a payload from the family directory."""
import json
from pathlib import Path
import tomllib
import build_i18n_pack
import build_redmi_watch_installer as shared
import generate_installer_ui_assets as assets

TARGET = 'redmi-watch-6-3.100.043'
ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'watchfaces/canopus-installer-prod' / TARGET / 'src'
BUILD = ROOT / 'watchfaces/canopus-installer/build' / TARGET
FACE = BUILD / 'face'
FACE_VERSION = 0x00010006
RESOURCE_TAG = f'{FACE_VERSION:x}'
SUP = f'canopus_supervisor-{TARGET}-{RESOURCE_TAG}.bin'
META = f'canopus_insmod-{TARGET}-{RESOURCE_TAG}.bin'


def render():
    text = (SOURCE / 'main.lua').read_text(encoding='utf-8')
    blocks = {
        'VERSION': 'local CANOPUS_VERSION = ' + json.dumps(assets.canopus_version()),
        'RESOURCE_TAG': 'local CANOPUS_RESOURCE_TAG = ' + json.dumps(RESOURCE_TAG),
        'LOADER': 'local insmod_loader = (function()\n' + (SOURCE / 'insmod.lua').read_text() + '\nend)()',
        'PROGRESS': 'local progress = (function()\n' + shared.PROGRESS.read_text() + '\nend)()',
        'UI': 'local installer_ui = (function()\n' + (shared.COMMON / 'installer_ui.lua').read_text() + '\nend)()',
    }
    for key, block in blocks.items():
        marker = '-- @CANOPUS_' + key + '@'
        if text.count(marker) != 1:
            raise ValueError(marker)
        text = text.replace(marker, block)
    if TARGET not in text or '3.100.031' in text or 'staged_loader' in text:
        raise ValueError('wrong RW6 loader')
    return text.encode()


def profile(elf):
    config = tomllib.loads((ROOT / 'targets' / TARGET / 'target.toml').read_text())
    for token in (TARGET.encode() + b'\0', config['firmware_build'].encode() + b'\0',
                  bytes.fromhex(config['firmware_sha256'])):
        if token not in elf:
            raise ValueError('Supervisor does not match P65 3.100.043')
    return shared.native_profile(TARGET, elf)


def main():
    elf = (BUILD / 'canopus_supervisor.elf').read_bytes()
    meta = profile(elf)
    FACE.mkdir(parents=True, exist_ok=True)
    # The build directory is disposable; remove stale target resource names so
    # a package cannot pick up an older ELF/profile beside the new pair.
    for pattern in ('canopus_supervisor-*.bin', 'canopus_insmod-*.bin'):
        for old in FACE.glob(pattern):
            old.unlink()
    (FACE / SUP).write_bytes(elf)
    (FACE / META).write_bytes(meta)
    (FACE / 'main.lua').write_bytes(render())
    (FACE / 'manager_icon.bin').write_bytes((ROOT / 'watchfaces/canopus-installer/manager_icon.bin').read_bytes())
    (FACE / 'canopus_i18n.bin').write_bytes(build_i18n_pack.build_pack_bytes())
    assets.write_assets('wide', FACE)
    print('Staged single-target .043 face:', FACE)


if __name__ == '__main__':
    main()
