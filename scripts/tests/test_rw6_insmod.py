"""Regression checks for the P65 native Supervisor entry and Lua installer."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import build_redmi_watch_installer as installer

TARGET = "redmi-watch-6-3.100.031"


class NativeInstallerTests(unittest.TestCase):
    def test_native_face_has_no_staged_fallback(self):
        self.assertEqual((installer.FAMILY / "main.lua").read_text(), installer.render())
        source = installer.render(native_only=True)
        self.assertIn("insmod ", source)
        self.assertNotIn("load_supervisor_cave", source)
        self.assertNotIn("canopus_stage1-", source)

    @unittest.skipUnless(shutil.which("clang") and shutil.which("ld.lld"), "needs ARM clang and LLD")
    def test_entry_and_payload_validation(self):
        for target in (TARGET, "redmi-watch-6-3.100.043"):
            with self.subTest(target=target):
                self.check_payload(target)

    def check_payload(self, target):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            obj, binary = work / "entry.o", work / "module.elf"
            name = "canopus_supervisor_module_initialize"
            subprocess.run(["clang", "--target=arm-none-eabi", "-mcpu=cortex-m33", "-mthumb",
                            "-ffreestanding", "-c", "-x", "c", "-", "-o", obj],
                           input=f"int {name}(void) {{ return 0; }}".encode(), check=True)
            subprocess.run(["ld.lld", "-r", "-e", name, obj, "-o", binary], check=True)
            elf = binary.read_bytes()
            profile = installer.native_profile(target, elf)
            (work / "profile").write_bytes(profile)
            for wrong in (0, installer.native_entry(elf) + 2):
                with self.subTest(entry=wrong), self.assertRaises(ValueError):
                    installer.native_profile(target, elf[:24] + struct.pack("<I", wrong) + elf[28:])
            if not shutil.which("lua"):
                self.skipTest("Lua interpreter required for readback test")
            subprocess.run(["lua", "-", installer.FAMILY / "src/insmod.lua", binary,
                            work / "profile", target], input=r'''
local function read(path)
    local file = assert(io.open(path, "rb"))
    local bytes = file:read("*a")
    file:close()
    return bytes
end
local elf, meta, id = read(arg[2]), read(arg[3]), arg[4]
local storage = {["canopus_insmod-"..id..".bin"] = meta}
local resource = "canopus_supervisor-"..id..".bin"
local calls, corrupt = 0, true
local loader = dofile(arg[1]).create({
    script_path = "",
    read_all = function(path) return storage[path] end,
    write_all = function(path, data)
        storage[path] = corrupt and data:sub(2) or data
        return true
    end,
    run = function(command)
        assert(command == "insmod /data/canopus/supervisor.elf canopus_supervisor")
        calls = calls + 1
        return false
    end,
})
local other = id:sub(-3) == "043" and "redmi-watch-6-3.100.031" or "redmi-watch-6-3.100.043"
storage["canopus_insmod-"..other..".bin"] = meta
assert(not loader.select_target(other))
assert(not loader.select_target("xiaomi-band-10-pro-3.101.043"))
assert(loader.select_target(id))
storage[resource] = elf:sub(1, 24)..string.rep("\0", 4)..elf:sub(29)
assert(not loader.resources_ready())
storage[resource] = elf:sub(1, -2)..string.char(elf:byte(-1) ~ 1)
assert(not loader.verify_supervisor() and not loader.load_supervisor() and calls == 0)
storage[resource] = elf
assert(loader.verify_supervisor())
assert(not loader.load_supervisor() and calls == 0)
corrupt = false
assert(not loader.load_supervisor() and calls == 1)
''', text=True, check=True)
