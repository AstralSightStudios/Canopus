"""Generated entry stability and executable n67/o66 installer flows."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import struct
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import build_i18n_pack
import build_n67_installer
import build_o66_installer


class V8InstallerFlowTests(unittest.TestCase):
    def test_generated_entries_match_templates(self):
        family = ROOT / "watchfaces/canopus-installer-prod"
        self.assertEqual((family / "xiaomi-band-9-pro/main.lua").read_text(),
                         build_n67_installer.render())
        for path in ("main.lua", "watchface/fprj/app/lua/main.lua"):
            self.assertEqual((family / "xiaomi-band-10" / path).read_text(),
                             build_o66_installer.render_entry())

    def test_progress_registration_failure_cleanup_and_page_close(self):
        lua = os.environ.get("LUA") or shutil.which("lua")
        if not lua:
            self.skipTest("Lua 5.4 interpreter is required")
        with tempfile.TemporaryDirectory(prefix="canopus-v8-flow-") as work:
            directories = {}
            for family, versions in (("xiaomi-band-9-pro", ("3.1.190",)),
                                     ("xiaomi-band-10", ("3.1.28", "3.1.33"))):
                directory = Path(work) / family
                directory.mkdir()
                directories[family] = str(directory) + "/"
                targets = tuple(f"{family}-{version}" for version in versions)
                original_read=Path.read_text
                def read_source(path,*args,**kwargs):
                    if path==ROOT/"watchfaces/canopus-installer-prod/xiaomi-band-11/src/native_loader.lua":
                        # Loader execution is covered by the ARM stage tests;
                        # this seam verifies the actual installer/UI protocol.
                        return "return {load=function() TEST_RESIDENT=true; return true end, release=function() end}"
                    return original_read(path,*args,**kwargs)
                with patch.object(Path,"read_text",read_source):
                    (directory / "main.lua").write_text(build_o66_installer.render_entry(targets))
                icon = (struct.pack("<I", 5 | (1 << 10) | (1 << 21)) if family == "xiaomi-band-9-pro"
                        else bytes.fromhex("191000000100010004000000"))
                (directory / "manager_icon.bin").write_bytes(icon + bytes(4))
                (directory / "canopus_i18n.bin").write_bytes(build_i18n_pack.build_pack_bytes())
                supervisor = bytearray(512)
                supervisor[:7] = b"\x7fELF\x01\x01\x01"
                struct.pack_into("<HH", supervisor, 16, 1, 40)
                for target in targets:
                    (directory / f"canopus_loader_profile-{target}.bin").write_text(
                        f'return {{target_id="{target}", loader_family="lua-owned-stage1-stage2"}}')
                    for kind, data in (("stage1", b"stage1"), ("stage2", b"stage2"),
                                       ("supervisor", supervisor)):
                        (directory / f"canopus_{kind}-{target}.bin").write_bytes(data)
                for version in versions:
                    for mode in ("ok", "fail", "cancel"):
                        with self.subTest(family=family, version=version, mode=mode):
                            subprocess.run([lua, "scripts/lua/test_v8_installer_flow.lua",
                                            family, version, mode, str(directory) + "/"],
                                           cwd=ROOT, check=True)
            subprocess.run([lua, "scripts/lua/test_v8_installer_flow.lua",
                            "xiaomi-band-10", "3.1.99", "unsupported",
                            directories["xiaomi-band-10"]], cwd=ROOT, check=True)



if __name__ == "__main__":
    unittest.main()
