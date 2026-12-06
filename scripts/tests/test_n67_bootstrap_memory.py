"""Exact n67 reset code owns the SRAM formerly used by the installer cave."""
import hashlib
import os
from pathlib import Path
import struct
import tomllib
import unittest
ROOT = Path(__file__).resolve().parents[2]
TARGET = 'xiaomi-band-9-pro-3.1.190'

class N67BootstrapMemoryTests(unittest.TestCase):
    def test_installer_never_overwrites_firmware_ram_text(self):
        firmware = os.environ.get('CANOPUS_N67_FIRMWARE')
        if not firmware:
            self.skipTest('Exact n67 firmware is required')
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS
        from unicorn.arm_const import UC_ARM_REG_LR
        blob = Path(firmware).read_bytes()
        self.assertEqual(hashlib.sha256(blob).hexdigest(),
                         '3e264bc267431ec71843cc7c2e4acd928b9280ea39ee1cd888636adcebabf82f')
        uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.mem_map(0x0c080000, 0x800000)
        uc.mem_map(0x2c080000, 0x800000)
        uc.mem_map(0x20000000, 0x160000)
        uc.mem_write(0x0c080000, blob)
        uc.mem_write(0x2c080000, blob)
        uc.reg_write(UC_ARM_REG_LR, 0x2015f001)
        uc.emu_start(0x0c080951, 0x2015f000, count=200000)
        start, source, end = struct.unpack_from('<3I', blob, 0x980)
        self.assertEqual((start, source, end), (0x2c0823b4, 0x200765c0, 0x2c08d040))
        original = blob[0x23b4:0xd040]
        self.assertEqual(bytes(uc.mem_read(source, len(original))), original)
        # The actual boot copy includes both stage-0 and stage-1 of the old loader.
        self.assertNotEqual(bytes(uc.mem_read(0x20080000, 32)), bytes(32))
        self.assertNotEqual(bytes(uc.mem_read(0x20080100, 32)), bytes(32))
        profile = ROOT / 'targets' / TARGET / 'loader/owned.toml'
        self.assertTrue(profile.is_file(),
                        'n67 installer overwrites live firmware RAM text at 0x20080000; use owned memory')
        entry = (ROOT / 'watchfaces/canopus-installer-prod/xiaomi-band-9-pro/main.lua').read_text()
        self.assertNotIn('20080000', entry)
        self.assertIn('native_loader.load', entry)

if __name__ == '__main__':
    unittest.main()
