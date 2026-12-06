"""Empty Manager must retain the stock native entry animation path."""
import os
from pathlib import Path
import struct
import unittest
from test_o66_launcher import O66LauncherTests


class EmptyManagerAnimationTests(unittest.TestCase):
    setUpClass = O66LauncherTests.__dict__['setUpClass']
    call = O66LauncherTests.call
    word = staticmethod(O66LauncherTests.word)
    half = staticmethod(O66LauncherTests.half)
    string = staticmethod(O66LauncherTests.string)
    machine = O66LauncherTests.machine
    load_machine = O66LauncherTests.load_machine

    def test_original_transition_animates_manager_without_publishing_a_module(self):
        firmware = Path(os.environ.get('CANOPUS_O66_FIRMWARE', 'fwbins/xiaomi-band-10-3.1.28/vela_ap.bin'))
        if not firmware.exists():
            self.skipTest('Exact 3.1.28 firmware is required')
        raw = firmware.read_bytes()
        u = self.machine()
        u.mem_write(0x0C0A0000, raw)
        u.mem_write(0x2C0A0000, raw)
        slot, table = [self.call(u, 'fixture_address', i) for i in (12, 13)]
        u.mem_write(slot, struct.pack('<I', table))
        self.expected_app_id = 0xCA
        page, previous = 0x20308000, 0x20309000
        u.mem_write(page + 0x16, struct.pack('<H', 0xCA))
        u.mem_write(page + 0x30, struct.pack('<I', 0x2030A000))
        u.mem_write(previous + 0x30, struct.pack('<I', 0x2030B000))
        # The real transition reads global->activity_dispatch->classifier.
        u.mem_write(0x20081420, struct.pack('<I', table))
        seen = []
        allocations = 0
        def native(uc, pc, size, data):
            nonlocal allocations
            r = self.regs
            result = 0
            if pc == 0x0C4723B8:
                result = 2  # foreground screen permits animation
            elif pc == 0x0C4630A4:
                result = 0x20310000 + allocations * 16
                allocations += 1
            elif pc in (0x0C463500, 0x0C4636D8, 0x0C463058):
                seen.append(pc)
            uc.reg_write(r.UC_ARM_REG_R0, result)
            uc.reg_write(r.UC_ARM_REG_PC, uc.reg_read(r.UC_ARM_REG_LR))
        for pc in (0x0C46210A, 0x0C4723B8, 0x0C44DAD0, 0x0C44DC40,
                   0x0C4630A4, 0x0C4620D8, 0x0C463500, 0x0C4636D8, 0x0C463058):
            u.hook_add(self.unicorn.UC_HOOK_CODE, native, begin=pc, end=pc)
        self.symbols['stock_transition'] = 0x0C44DC99
        self.call(u, 'stock_transition', page, 0, previous, 0)
        self.assertEqual(seen, [0x0C463058, 0x0C463058])
        # No fixture_publish / no module: Manager registration alone fixes it.
        self.assertEqual(self.call(u, 'fixture_manager_install'), 0)
        seen.clear()
        self.call(u, 'stock_transition', page, 0, previous, 0)
        self.assertEqual(seen, [0x0C4636D8, 0x0C463500])
        classifier = self.word(u, self.word(u, slot) + 13 * 4)
        self.symbols['classifier'] = classifier
        for app_id, expected in [(0xCA, 0), (0x32, 0), (0xCC, 1)]:
            self.assertEqual(self.call(u, 'classifier', app_id), expected)
        self.assertEqual(self.call(u, 'fixture_manager_install'), 0)
        self.assertEqual(self.word(u, self.word(u, slot) + 13 * 4), classifier)


if __name__ == '__main__':
    unittest.main(defaultTest='EmptyManagerAnimationTests')
