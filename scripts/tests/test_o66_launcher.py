"""Exercise the 3.1.28 managed app backend with modeled firmware calls."""
import tempfile
import os
import unittest
from pathlib import Path
import struct

from test_service_timer_pump import ROOT, SRAM, SRAM_SIZE, build_image
from test_native_registration import NativeRegistrationTests as Registration, SOURCES


class O66LauncherTests(unittest.TestCase):
    call = Registration.call
    word = staticmethod(Registration.word)
    half = staticmethod(Registration.half)
    string = staticmethod(Registration.string)

    @classmethod
    def setUpClass(cls):
        import importlib.util
        import shutil
        try:
            import unicorn
            from unicorn import arm_const
        except ImportError as exc:
            raise unittest.SkipTest("Python unicorn is required") from exc

        cls.unicorn, cls.regs = unicorn, arm_const
        spec = importlib.util.spec_from_file_location("o66_elf", ROOT / "tests/hook/test_thumb.py")
        helper = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(helper)
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        try:
            target = "xiaomi-band-10-3.1.28"
            defines = ["-DCANOPUS_MGR_APPINFO_1028", "-DCANOPUS_MGR_SCREEN_WIDTH=212"]
            cc, linker = shutil.which("clang"), shutil.which("ld.lld")
            if not cc or not linker:
                raise unittest.SkipTest("ARM clang and ld.lld are required")
            cls.image = build_image(
                Path(work.name), target, defines, cc, linker, helper.load_elf,
                wrapper_source=f'#include "{ROOT}/tests/host/test_o66_launcher.c"\nint fixture_manager_install(void) {{ return canopus_manager_native_install(); }}\n',
                exports=("fixture_publish", "fixture_step", "fixture_status", "fixture_address",
                         "fixture_callback", "fixture_is_open", "fixture_module_cache_policy", "fixture_manager_install"),
                sources=(*SOURCES, "sdk/c/canopus_aeabi_mem.c"))
            haptic_dir = Path(work.name) / "haptics"
            haptic_dir.mkdir()
            from subprocess import run
            run(["python3", str(ROOT / "scripts/generate_band9_loader_config.py"),
                 "--profile", str(ROOT / "targets" / target / "loader/bootstrap.toml"),
                 "--target-toml", str(ROOT / "targets" / target / "target.toml"),
                 "--header", str(haptic_dir / "canopus_band9_loader_config.h")],
                check=True, capture_output=True, text=True)
            cls.haptic_image = build_image(
                haptic_dir, target, defines, cc, linker, helper.load_elf,
                wrapper_source=r'''
#include "canopus_supervisor_platform.c"
int fixture_vibrate(uint32_t preset) { return sup_vibrate_preset(0, preset); }
int fixture_cancel(void) { return sup_vibrate_cancel(0); }
uint32_t fixture_run_address(void) { return CANOPUS_SUP_VIBRATOR_RUN; }
uint32_t fixture_cancel_address(void) { return CANOPUS_SUP_VIBRATOR_CANCEL; }
''',
                exports=("fixture_vibrate", "fixture_cancel",
                         "fixture_run_address", "fixture_cancel_address"),
                sources=("sdk/c/canopus_aeabi_mem.c",))
        except Exception as exc:
            if hasattr(exc, "stderr"):
                raise RuntimeError(exc.stderr) from exc
            raise

    def load_machine(self, image):
        u = self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,
                            self.unicorn.UC_MODE_THUMB | self.unicorn.UC_MODE_MCLASS)
        u.mem_map(SRAM, SRAM_SIZE)
        u.mem_map(0x0C000000, 0x00800000)
        blob, segments, self.symbols = image
        for segment in segments:
            if segment[0] == 1 and segment[4]:
                u.mem_write(segment[2], blob[segment[1]:segment[1] + segment[4]])
        return u

    def machine(self):
        u = self.load_machine(self.image)
        u.mem_write(0x200813C4, struct.pack("<I", 0x0C44D505))
        u.mem_map(0x2C000000, 0x00800000)
        dispatch_slot, dispatch_table, classifier = [self.call(u, "fixture_address", i) for i in (12, 13, 14)]
        u.mem_write(dispatch_slot, struct.pack("<I", dispatch_table))
        u.mem_write(dispatch_table + 13 * 4, struct.pack("<I", classifier))
        # The actual stock classifier: app_id > 0x5c.
        u.mem_write(classifier & ~1, bytes.fromhex("5c288cbf002001207047"))
        self.mutations = []
        self.expected_app_id = 0xCC
        self.app = self.page = 0
        self.item = 0x20302000
        self.order = 0x20303000
        self.tile = 0x20304000
        self.existing = 0
        self.insert_succeeds = True
        self.reset_succeeds = True
        addresses = [self.call(u, "fixture_address", i) for i in range(12)]
        self.instance, self.items, self.order_list = addresses[5:8]
        self.title = None
        u.mem_write(self.items, struct.pack("<II", 20, 0))
        u.mem_write(self.order_list, struct.pack("<II", 4, 0))

        def firmware(uc, address, size, data):
            r = self.regs
            first = uc.reg_read(r.UC_ARM_REG_R0)
            second = uc.reg_read(r.UC_ARM_REG_R1)
            result = 0
            if address == addresses[0] & ~1:
                self.assertEqual(first, self.expected_app_id)
                result = self.app or self.existing
            elif address == addresses[1] & ~1:
                self.mutations.append("install")
                self.app = 0x20300000
                uc.mem_write(self.app, bytes(uc.mem_read(first, 64)))
                self.page = 0x20301000
                uc.mem_write(self.page, bytes(uc.mem_read(self.word(uc, second), 112)))
                self.assertEqual(uc.reg_read(r.UC_ARM_REG_R2), 5 if self.expected_app_id == 0xCA else 1)
            elif address == addresses[2] & ~1:
                self.assertEqual(first, self.app)
                self.mutations.append("load")
                uc.mem_write(self.item, struct.pack("<H", 0xCC))
                uc.mem_write(self.items + 4, struct.pack("<I", self.item))
                result = self.item
            elif address == addresses[3] & ~1:
                self.assertEqual(first, self.item)
                self.assertEqual(self.word(uc, self.instance), 1)
                self.mutations.append("insert")
                if self.insert_succeeds:
                    uc.mem_write(self.item + 12, struct.pack("<I", self.tile))
                result = 31  # positive log result even if no tile was created
            elif address == addresses[4] & ~1:
                if getattr(self, 'execute_reset', False):
                    return
                self.assertEqual(self.word(uc, self.instance), 1)
                self.mutations.append("order")
                if self.reset_succeeds:
                    uc.mem_write(self.order, struct.pack("<H", 0xCC))
                    uc.mem_write(self.order_list + 4, struct.pack("<I", self.order))
            elif address == addresses[11] & ~1:
                if getattr(self, 'execute_reset', False):
                    return
                self.mutations.append("order")
                if self.reset_succeeds:
                    uc.mem_write(self.order_list + 4, struct.pack("<I", self.order))
                    result = self.order
            elif address == addresses[8] & ~1:
                self.title = self.string(uc, second)
                result = self.tile
            uc.reg_write(r.UC_ARM_REG_R0, result)
            uc.reg_write(r.UC_ARM_REG_PC, uc.reg_read(r.UC_ARM_REG_LR))

        for address in [*addresses[:5], *addresses[8:]]:
            u.hook_add(self.unicorn.UC_HOOK_CODE, firmware, begin=address & ~1, end=address & ~1)
        return u

    def test_module_page_retains_paused_view(self):
        u = self.machine()
        policy = self.call(u, "fixture_module_cache_policy")
        self.assertEqual(policy, 6)
        firmware = Path(os.environ.get("CANOPUS_O66_FIRMWARE",
                                       ROOT / "fwbins/xiaomi-band-10-3.1.28/vela_ap.bin"))
        if not firmware.exists():
            self.skipTest("Exact 3.1.28 firmware is required for cache lifecycle execution")
        image = firmware.read_bytes()
        address = 0x0C44DA4C
        u.mem_write(address, image[address - 0x0C0A0000:address - 0x0C0A0000 + 0x76])
        self.symbols["fixture_pop_cache"] = address | 1
        calls = []
        def lifecycle(uc, pc, size, data):
            calls.append(pc)
            uc.reg_write(self.regs.UC_ARM_REG_PC, uc.reg_read(self.regs.UC_ARM_REG_LR))
        for callback in (0x0C44B850, 0x0C44B890, 0x0C44D8A0):
            u.hook_add(self.unicorn.UC_HOOK_CODE, lifecycle, begin=callback, end=callback)
        page = 0x20305000
        u.mem_write(page + 41, bytes([4]))
        self.call(u, "fixture_pop_cache", page)
        self.assertEqual(calls, [0x0C44B850, 0x0C44B890, 0x0C44D8A0])
        calls.clear()
        u.mem_write(page + 41, bytes([policy]))
        self.call(u, "fixture_pop_cache", page)
        self.assertEqual(calls, [0x0C44B850])

    def test_o66_managed_entry(self):
        u = self.machine()
        self.assertEqual(self.call(u, "fixture_publish"), 0)
        self.assertEqual(self.mutations, [])
        self.assertEqual(self.call(u, "fixture_step"), 1)
        self.assertEqual(self.mutations, ["install"])
        self.assertEqual(self.string(u, self.word(u, self.app + 8)), "com.canopus.module.neomusic")
        self.assertEqual(self.half(u, self.page + 0x14), 0)
        self.assertEqual(self.half(u, self.page + 0x16), 0xCC)
        self.assertEqual(u.mem_read(self.app + 60, 1)[0], 2)
        label_offset = self.call(u, "fixture_callback", 2)
        self.symbols["stock_label"] = self.word(u, self.app + label_offset)
        self.assertEqual(self.string(u, self.call(u, "stock_label")),
                         "NeoMusic")

        for _ in range(3):
            self.assertEqual(self.call(u, "fixture_step"), 1)
        self.assertEqual(self.mutations, ["install"])
        self.assertEqual(self.call(u, "fixture_status"), 1)
        u.mem_write(self.instance, struct.pack("<I", 1))
        self.assertEqual(self.call(u, "fixture_step"), 1)
        self.assertEqual(self.mutations, ["install", "load", "insert", "order"])
        self.assertEqual(self.call(u, "fixture_status"), 2)
        self.assertEqual(self.call(u, "fixture_step"), 0)

        # Firmware invokes callbacks on its own copy of the page descriptor.
        self.symbols["stock_create"] = self.word(u, self.page + self.call(u, "fixture_callback", 0))
        self.symbols["stock_destroy"] = self.word(u, self.page + self.call(u, "fixture_callback", 1))
        for _ in range(2):
            self.assertEqual(self.call(u, "stock_create", self.page, self.tile, 0), 0)
            self.assertEqual(self.title, "NeoMusic")
            self.assertEqual(self.call(u, "fixture_is_open"), 1)
            self.assertEqual(self.call(u, "stock_destroy", self.page), 0)
            self.assertEqual(self.call(u, "fixture_is_open"), 0)

    def test_existing_stock_entry_is_not_duplicated(self):
        u = self.machine()
        self.assertEqual(self.call(u, "fixture_publish"), 0)
        self.assertEqual(self.call(u, "fixture_step"), 1)
        u.mem_write(self.instance, struct.pack("<I", 1))
        u.mem_write(self.items + 4, struct.pack("<I", self.item))
        u.mem_write(self.order_list + 4, struct.pack("<I", self.order))
        u.mem_write(self.item, struct.pack("<H", 0xCC))
        u.mem_write(self.order, struct.pack("<H", 0xCC))
        self.assertEqual(self.call(u, "fixture_step"), 1)
        self.assertEqual(self.call(u, "fixture_status"), 2)
        self.assertEqual(self.mutations, ["install"])

    def test_missing_tile_and_missing_order_are_failures(self):
        for missing_tile in (True, False):
            with self.subTest(missing_tile=missing_tile):
                u = self.machine()
                self.insert_succeeds = not missing_tile
                self.reset_succeeds = missing_tile
                self.assertEqual(self.call(u, "fixture_publish"), 0)
                self.assertEqual(self.call(u, "fixture_step"), 1)
                u.mem_write(self.instance, struct.pack("<I", 1))
                self.assertLess(self.call(u, "fixture_step"), 0)
                self.assertEqual(self.call(u, "fixture_status"), 3)
                self.assertEqual("order" in self.mutations, not missing_tile)

    def test_existing_firmware_app_id_is_left_alone(self):
        u = self.machine()
        self.existing = 0x20300000
        self.assertEqual(self.call(u, "fixture_publish"), 0)
        self.assertLess(self.call(u, "fixture_step"), 0)
        self.assertEqual(self.call(u, "fixture_status"), 3)
        self.assertEqual(self.mutations, [])

    def test_stock_haptic_preset_uses_a_12_byte_block_and_owned_id(self):
        u = self.load_machine(self.haptic_image)
        run = self.call(u, "fixture_run_address") & ~1
        cancel = self.call(u, "fixture_cancel_address") & ~1
        calls = []
        next_result = 73

        def firmware(uc, address, size, data):
            r = self.regs
            first = uc.reg_read(r.UC_ARM_REG_R0)
            if address == run:
                calls.append(struct.unpack("<III", uc.mem_read(first, 12)))
                uc.reg_write(r.UC_ARM_REG_R0, next_result & 0xffffffff)
            else:
                calls.append(first)
            uc.reg_write(r.UC_ARM_REG_PC, uc.reg_read(r.UC_ARM_REG_LR))

        for address in (run, cancel):
            u.hook_add(self.unicorn.UC_HOOK_CODE, firmware, begin=address, end=address)
        self.assertEqual(self.call(u, "fixture_vibrate", 2), -38)
        self.assertEqual(calls, [])
        self.assertEqual(self.call(u, "fixture_vibrate", 1), 0)
        next_result = -5
        self.assertEqual(self.call(u, "fixture_vibrate", 1), -16)
        self.assertEqual(self.call(u, "fixture_cancel"), 0)
        self.assertEqual(self.call(u, "fixture_cancel"), 0)
        self.assertEqual(calls, [(18, 0, 0), (18, 0, 0), 73])


if __name__ == "__main__":
    unittest.main(defaultTest="O66LauncherTests")
