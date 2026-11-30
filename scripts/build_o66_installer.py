#!/usr/bin/env python3
"""Build exact-target Lua-owned installer resources"""
import hashlib
import json
from pathlib import Path
import sys
import tomllib
import zlib

from build_band11_installer import build_stages

ROOT = Path(__file__).resolve().parents[1]


def load_profile(target):
    pack = ROOT / 'targets' / target
    metadata = tomllib.loads((pack / 'target.toml').read_text())
    profile = tomllib.loads((pack / 'loader/owned.toml').read_text())
    for key in ('target_id', 'firmware_sha256'):
        if profile[key] != metadata[key]:
            raise ValueError(f'bootstrap identity mismatch {key}')
    return profile


BAND10_TARGETS = ("xiaomi-band-10-3.1.28", "xiaomi-band-10-3.1.33")


def render_entry(targets=BAND10_TARGETS):
    versions = {}
    for target in targets:
        metadata = tomllib.loads((ROOT / 'targets' / target / 'target.toml').read_text())
        version = metadata['firmware_version']
        if version in versions:
            raise ValueError(f'duplicate installer firmware version: {version}')
        versions[version] = target
    table = '{\n' + ''.join(f'  [{json.dumps(version)}] = {json.dumps(target)},\n'
                            for version, target in sorted(versions.items())) + '}'
    template = (ROOT / 'watchfaces/canopus-installer-prod/xiaomi-band-10/main.in.lua').read_text()
    loader = (ROOT / 'watchfaces/canopus-installer-prod/xiaomi-band-11/src/native_loader.lua').read_text()
    marker = '-- @CANOPUS_OWNED_LOADER@'
    target_marker = '@CANOPUS_TARGETS@'
    if template.count(marker) != 1 or template.count(target_marker) != 1:
        raise ValueError('installer entry marker mismatch')
    return template.replace(target_marker, table).replace(
        marker, 'local native_loader = (function()\n' + loader + '\nend)()')



def bundle_resources(output, sources):
    """Combine already-built Band10 resources, retaining exact payload bytes."""
    if set(sources) != set(BAND10_TARGETS):
        raise ValueError('Band10 family bundle requires both 3.1.28 and 3.1.33')
    resources = {}
    for target, directory in sources.items():
        directory = Path(directory)
        for kind in ('loader_profile', 'stage1', 'stage2', 'supervisor'):
            name = f'canopus_{kind}-{target}.bin'
            resources[name] = (directory / name).read_bytes()
        icon = (directory / 'manager_icon.bin').read_bytes()
        if 'manager_icon.bin' in resources and resources['manager_icon.bin'] != icon:
            raise ValueError('manager icon differs between installer targets')
        resources['manager_icon.bin'] = icon
    out = Path(output)
    out.mkdir(parents=True, exist_ok=True)
    # This directory is a dedicated resource bundle, never a Supervisor build.
    expected = set(resources) | {'main.lua'}
    if any(p.name not in expected for p in out.iterdir()):
        raise ValueError('bundle output directory contains unrelated resources')
    for name, content in resources.items():
        (out / name).write_bytes(content)
    (out / 'main.lua').write_text(render_entry(BAND10_TARGETS))
    print(f'Band10 family resources: {len(BAND10_TARGETS)} targets, {len(expected)} files -> {out}')


def main():
    if sys.argv[1] == '--bundle-resources':
        output, *entries = sys.argv[2:]
        sources = dict(entry.split('=', 1) for entry in entries)
        if len(sources) != len(entries):
            raise ValueError('duplicate bundle target')
        bundle_resources(output, sources)
        return
    if sys.argv[1] == '--platform-config':
        target, destination = sys.argv[2:]
        profile = load_profile(target)
        lines = ['#ifndef CANOPUS_BAND9_LOADER_CONFIG_H',
                 '#define CANOPUS_BAND9_LOADER_CONFIG_H', '#include <stdint.h>']
        lines += [f'#define {name} UINT32_C(0x{value:08x})'
                  for name, value in profile['platform'].items()]
        Path(destination).write_text('\n'.join(lines + ['#endif', '']))
        return
    target, supervisor_path, output = sys.argv[1:]
    profile = load_profile(target)
    out = Path(output)
    work = ROOT / 'watchfaces/canopus-installer/build' / target
    work.mkdir(parents=True, exist_ok=True)
    header = '#ifndef CANOPUS_BAND11_ADDRESSES_H\n#define CANOPUS_BAND11_ADDRESSES_H\n'
    header += ''.join(f'#define {key} 0x{value:08x}u\n' for key, value in profile['addresses'].items())
    (work / 'canopus_band11_addresses.h').write_text(header + '#endif\n')
    if any(int(address, 16) % 4 for address in profile['fingerprints']):
        raise ValueError('firmware fingerprints require word-aligned addresses')
    supervisor = Path(supervisor_path).read_bytes()
    stage1, stage2 = build_stages(work, supervisor, target)
    addresses = profile['addresses']
    lua = dict(target_id=target, loader_family='lua-owned-stage1-stage2',
               status='STATIC_RECOVERED', device_status='NOT_PROBED')
    for name, macro in {'mpu_bitmap': 'B11_MPU_BITMAP', 'umem_slot': 'B11_UMEM_SLOT',
                        'umem_descriptor': 'B11_UMEM_DESCRIPTOR', 'cache_d_clean': 'B11_CACHE_D_CLEAN',
                        'cache_barrier': 'B11_CACHE_BARRIER', 'cache_i_invalidate': 'B11_CACHE_I_INVALIDATE'}.items():
        lua[name] = addresses[macro]
    for name, data in [('stage1', stage1), ('stage2', stage2), ('supervisor', supervisor)]:
        lua[name + '_size'] = len(data)
        lua[name + '_crc'] = zlib.crc32(data)
        (out / f'canopus_{name}-{target}.bin').write_bytes(data)
    source = 'return {\n' + ''.join(f'  {key} = {json.dumps(value)},\n' for key, value in lua.items())
    source += '  fingerprints = {\n' + ''.join(
        f'    {{{address}, 0x{word:08x}}},\n' for address, word in profile['fingerprints'].items()) + '  },\n}\n'
    (out / f'canopus_loader_profile-{target}.bin').write_text(source)
    main = render_entry((target,))
    (out / 'main.lua').write_text(main)
    project_main = out / 'watchface/fprj/app/lua/main.lua'
    if project_main.is_file():
        project_main.write_text(main)
    (work / 'owned-manifest.json').write_text(json.dumps({
        'target': target, 'firmware_sha256': profile['firmware_sha256'],
        'resources': {name: {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                      for name, data in [('stage1', stage1), ('stage2', stage2), ('supervisor', supervisor)]}
    }, indent=2) + '\n')
    print(f'Lua-owned bootstrap {target} stage1={len(stage1)} stage2={len(stage2)} supervisor={len(supervisor)}')


if __name__ == '__main__':
    main()
