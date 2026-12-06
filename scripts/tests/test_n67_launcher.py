"""N67 Manager installation must not call the stock UI sorter with NULL."""
import hashlib
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import tempfile
import unittest

import test_native_registration as registration
from test_service_timer_pump import ROOT, SRAM, SRAM_SIZE, build_image


class N67LauncherTests(unittest.TestCase):
    call = registration.NativeRegistrationTests.call
    word = staticmethod(registration.NativeRegistrationTests.word)

    @classmethod
    def setUpClass(cls):
        try:
            import unicorn
            from unicorn import arm_const
        except ImportError as exc:
            raise unittest.SkipTest("Python unicorn is required") from exc
        cls.unicorn, cls.regs = unicorn, arm_const
        firmware = os.environ.get("CANOPUS_N67_FIRMWARE")
        if not firmware:
            raise unittest.SkipTest("Exact n67 3.1.190 firmware is required")
        cls.firmware = Path(firmware).read_bytes()
        assert hashlib.sha256(cls.firmware).hexdigest() == (
            "3e264bc267431ec71843cc7c2e4acd928b9280ea39ee1cd888636adcebabf82f")
        spec = importlib.util.spec_from_file_location("n67_elf", ROOT / "tests/hook/test_thumb.py")
        helper = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(helper)
        work = tempfile.TemporaryDirectory(prefix="canopus-n67-launcher-")
        cls.addClassCleanup(work.cleanup)
        wrapper = '#include "' + str(ROOT / 'tests/host/test_o66_launcher.c') + '"\n'
        wrapper += 'int fixture_manager_install(void) { return canopus_manager_native_install(); }\n'
        wrapper += 'int fixture_manager_republish(void) { return canopus_manager_native_publish_launcher(); }\n'
        cls.image = build_image(
            Path(work.name), "xiaomi-band-9-pro-3.1.190",
            ["-DCANOPUS_MGR_APPINFO_190", "-DCANOPUS_MGR_HAS_MODULE_UI=1",
             "-DCANOPUS_MGR_HAS_LAUNCHER_PUBLISH=1", "-DCANOPUS_MGR_SCREEN_WIDTH=336"],
            shutil.which("clang"), shutil.which("ld.lld"), helper.load_elf,
            wrapper_source=wrapper, exports=("fixture_manager_install", "fixture_manager_republish", "fixture_address"),
            sources=(*registration.SOURCES, "sdk/c/canopus_aeabi_mem.c"))

    def test_manager_install_uses_n67_tile_and_never_resets_a_null_ui(self):
        u = self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,
                            self.unicorn.UC_MODE_THUMB | self.unicorn.UC_MODE_MCLASS)
        u.mem_map(SRAM, SRAM_SIZE)
        u.mem_map(0x0C000000, 0x01000000)
        u.mem_write(0x0C080000, self.firmware)
        u.mem_map(0x2C000000, 0x01000000)
        u.mem_write(0x2C080000, self.firmware)
        lma, start, end = struct.unpack_from('<III', self.firmware, 0x70)
        u.mem_write(start, self.firmware[lma - 0x2C080000:lma - 0x2C080000 + end - start])
        blob, segments, self.symbols = self.image
        for segment in segments:
            if segment[0] == 1 and segment[4]:
                u.mem_write(segment[2], blob[segment[1]:segment[1] + segment[4]])
        addresses = [self.call(u, "fixture_address", i) & ~1 for i in range(12)]
        # SRAM data addresses are naturally aligned, unlike callable Thumb entries.
        instance, items, orders = [self.call(u, "fixture_address", i) for i in (5, 6, 7)]
        app, item, order, tile, icon = (0x20300000, 0x20301000, 0x20302000,
                                       0x20303000, 0x20304000)
        for address, values in [(instance, (tile,)), (items, (24, 0, 0)),
                                (orders, (129, 0, 0))]:
            u.mem_write(address, struct.pack("<" + "I" * len(values), *values))
        installed = False
        inserted = []

        def native(uc, pc, size, data):
            nonlocal installed
            r = self.regs
            first = uc.reg_read(r.UC_ARM_REG_R0)
            result = 0
            if pc == addresses[0]:
                result = app if installed else 0
            elif pc == addresses[1]:
                uc.mem_write(app, bytes(uc.mem_read(first, 64)))
                installed = True
            elif pc == addresses[2]:
                uc.mem_write(item, struct.pack("<H", 0xCA))
                # N67 load_app_info puts icon source at +12; its tile is +16.
                uc.mem_write(item + 12, struct.pack("<I", icon))
                uc.mem_write(items + 4, struct.pack("<I", item))
                result = item
            elif pc == addresses[3]:
                inserted.append(first)
                uc.mem_write(item + 16, struct.pack("<I", tile))
            elif pc == addresses[11]:
                uc.mem_write(orders + 4, struct.pack("<I", order))
                result = order
            uc.reg_write(r.UC_ARM_REG_R0, result)
            uc.reg_write(r.UC_ARM_REG_PC, uc.reg_read(r.UC_ARM_REG_LR))

        for address in (addresses[i] for i in (0, 1, 2, 3, 11)):
            u.hook_add(self.unicorn.UC_HOOK_CODE, native, begin=address, end=address)
        faults = []
        def invalid(uc, access, address, size, value, data):
            faults.append((uc.reg_read(self.regs.UC_ARM_REG_PC), address))
            return False
        u.hook_add(self.unicorn.UC_HOOK_MEM_INVALID, invalid)
        # reset_order_info and lv_obj_get_child_count run as original firmware:
        # the old reset_order_info(0) reaches PC 0xc240760 and faults at address 8.
        try:
            result = self.call(u, "fixture_manager_install")
        except self.unicorn.UcError:
            self.fail(f"firmware fault(s): {[(hex(pc), hex(addr)) for pc, addr in faults]}")
        self.assertEqual(result, 0)
        try:
            self.assertEqual(self.call(u, "fixture_manager_republish"), 0)
        except self.unicorn.UcError:
            self.fail(f"republish firmware fault(s): {[(hex(pc), hex(addr)) for pc, addr in faults]}")
        self.assertEqual(inserted, [item])
        self.assertEqual(self.word(u, item + 16), tile)
        expected = b"com.canopus.manager\0"
        self.assertEqual(bytes(u.mem_read(order, len(expected))), expected)
        self.assertEqual(bytes(u.mem_read(order + 128, 1)), b"\x02")


if __name__ == "__main__":
    unittest.main()
