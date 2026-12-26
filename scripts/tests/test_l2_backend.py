"""Execute the real Cortex-M33 L2 shim against a modeled firmware boundary."""
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

try:
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS
    from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0
except ImportError:
    Uc = None

ROOT = Path(__file__).resolve().parents[2]


class L2ConfigTests(unittest.TestCase):
    def test_default_backend_follows_exact_target(self):
        with tempfile.TemporaryDirectory(prefix="canopus-l2-config-") as tmp:
            header = Path(tmp) / "canopus_l2_probe_config.h"
            for target, available in [
                ("xiaomi-band-10-pro-3.101.043", True),
                ("xiaomi-band-11-4.100.155", True),
                ("xiaomi-band-11-4.100.179", True),
                ("xiaomi-band-10-pro-3.101.036", True),
                ("xiaomi-band-9-3.1.32", True),
                ("xiaomi-band-9-pro-3.1.190", True),
                ("xiaomi-band-10-3.1.28", True),
                ("redmi-watch-6-3.100.031", True),
                ("redmi-watch-6-3.100.043", True),
                ("xiaomi-band-11-4.100.139", False),
            ]:
                with self.subTest(target=target):
                    subprocess.run([sys.executable, str(ROOT / "scripts/generate_l2_probe_config.py"),
                                    target, str(header)], check=True, capture_output=True)
                    config = header.read_text()
                    self.assertIn(f"#define CANOPUS_SUP_HAS_L2 {int(available)}", config)
                    self.assertEqual("L2_PROBE_BT_LOOP" in config, available)
                    # Every exact target has the owner pump that background timers need.
                    self.assertIn("#define CANOPUS_SUP_HAS_OWNER_PUMP 1", config)
                    self.assertIn("L2_PROBE_OWNER_TIMER_START", config)


@unittest.skipIf(Uc is None, "unicorn not installed; ARM L2 execution skipped")
class L2BackendTests(unittest.TestCase):
    def test_sram_hook_encrypted_queue_and_session_boundary(self):
        self.assertEqual(self.run_harness("tests/l2", "tests/l2/harness.c"), 0)

    def test_packet_owner_rx_with_nonzero_offset(self):
        self.assertEqual(self.run_harness("tests/l2", "tests/l2/harness.c", ["-DTEST_L2_PACKET_RX=1"]), 0)

    def test_owner_pump_without_transport(self):
        self.assertEqual(self.run_harness("tests/l2/pump", "tests/l2/pump_harness.c"), 0)

    def run_harness(self, config_dir, harness, extra_flags=()):
        if not shutil.which("clang") or not shutil.which("ld.lld"):
            self.skipTest("ARM compiler/linker not available")
        with tempfile.TemporaryDirectory(prefix="canopus-l2-arm-") as tmp:
            tmp = Path(tmp)
            includes = [config_dir, "sdk/c", "manager/service", "manager/protocol", "manager/package"]
            flags = ["--target=arm-none-eabi", "-mcpu=cortex-m33", "-mthumb", "-Os",
                     "-ffreestanding", "-fno-builtin", "-fno-unwind-tables",
                     "-fno-asynchronous-unwind-tables"]
            flags += list(extra_flags)
            flags += ["-I" + str(ROOT / p) for p in includes]
            objects = []
            for source in ["manager/service/canopus_supervisor_l2.c", harness]:
                obj = tmp / (Path(source).stem + ".o")
                subprocess.run(["clang", *flags, "-c", str(ROOT / source), "-o", str(obj)], check=True)
                objects.append(str(obj))
            elf = tmp / "probe.elf"
            subprocess.run(["ld.lld", "-Ttext=0x10000", "-Tdata=0x20001000", "-e", "exercise",
                            *objects, "-o", str(elf)], check=True)
            data = elf.read_bytes()
            machine = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
            machine.mem_map(0, 0x40000)
            machine.mem_map(0x20000000, 0x200000)
            phoff = struct.unpack_from("<I", data, 28)[0]
            entsize, count = struct.unpack_from("<HH", data, 42)
            for i in range(count):
                kind, offset, addr, _, size, _, _, _ = struct.unpack_from("<8I", data, phoff + i * entsize)
                if kind == 1 and size:
                    machine.mem_write(addr, data[offset:offset + size])
            machine.reg_write(UC_ARM_REG_SP, 0x201ff000)
            machine.reg_write(UC_ARM_REG_LR, 0x30001)
            entry = struct.unpack_from("<I", data, 24)[0]
            # The 2048-byte frame and queue burst cases take over 200k instructions.
            machine.emu_start(entry | 1, 0x30000, count=500000)
            self.assertEqual(machine.reg_read(UC_ARM_REG_PC), 0x30000,
                             "L2 harness did not return within the instruction budget")
            return machine.reg_read(UC_ARM_REG_R0)


if __name__ == "__main__":
    unittest.main()
