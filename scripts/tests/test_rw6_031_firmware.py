"""Replay the P65 .031 identity, executable spans and cross-build Thumb matches."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tomllib
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import fwlocate

PACK = ROOT / "targets/redmi-watch-6-3.100.031"
IDENTITY = json.loads((PACK / "evidence/firmware-identity.json").read_text())
ABI = json.loads((PACK / "evidence/abi-matches.json").read_text())


def image_offset(pc):
    # Executable aliases of the two copies in the AP startup code.
    for key in ("sram_copy", "psram_copy"):
        copy = ABI["memory"][key]
        begin, end = (int(x, 16) for x in copy["source"])
        offset = pc - int(copy["execute_alias"], 16)
        if 0 <= offset < end - begin:
            return begin - int(IDENTITY["boot"]["cached_base"], 16) + offset
    return pc - int(IDENTITY["boot"]["xip_base"], 16)


class WatchFirmwareTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ap = fwlocate.require(PACK.name).read_bytes()

    def test_ap_and_bindings(self):
        config = tomllib.loads((PACK / "target.toml").read_text())
        self.assertEqual(hashlib.sha256(self.ap).hexdigest(), config["firmware_sha256"])
        opacity = json.loads((PACK / "evidence/EVID-UI-P65-031-OPACITY-001.json").read_text())
        for artifact in opacity["artifacts"]:
            _, _, window = artifact["uri"].partition("#")
            if window:
                offset, size = (int(n, 16) for n in window.split("+"))
                digest = hashlib.sha256(self.ap[offset:offset + size]).hexdigest()
                self.assertEqual(digest, artifact["sha256"], artifact["role"])
        for key, identity in IDENTITY["strings"].items():
            offset = int(identity["file_offset"], 16)
            expected = config[key.removesuffix("_string")].encode() + b"\n"
            self.assertEqual(self.ap[offset:offset + len(expected)], expected)
        functions = ABI["matches"] | ABI["direct_calls"]
        for name, row in functions.items():
            offset = image_offset(int(row["entry"], 16))
            self.assertEqual(offset, int(row["file_offset"], 16), name)
            data = b"".join(self.ap[offset + a:offset + a + n] for a, n in row["spans"])
            self.assertEqual(hashlib.sha256(data).hexdigest(), row["code_sha256"], name)
            if "veneer_to" in row:
                self.assertEqual(struct.unpack_from("<I", self.ap, offset + 4)[0],
                                 int(row["veneer_to"], 16) | 1, name)
        for file in (PACK / "symbols").glob("*.json"):
            symbol = json.loads(file.read_text())
            if symbol["kind"] == "function":
                entry = int(functions[symbol["name"]]["entry"], 16)
                self.assertEqual(int(symbol["entry_address"], 16), entry, file.name)
                self.assertEqual(int(symbol["callable_address"], 16), entry | 1, file.name)

    def test_thumb_matches(self):
        source = fwlocate.require(ABI["source_target"]).read_bytes()
        self.assertEqual(hashlib.sha256(source).hexdigest(), ABI["source_sha256"])
        try:
            import capstone
        except ImportError:
            self.skipTest("Capstone is required to replay thumb-full-v1")
        sys.path.insert(0, str(ROOT / "tools/fw-match"))
        from fingerprint_corpus import fingerprint
        md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB | capstone.CS_MODE_MCLASS)
        md.detail = True
        for name, row in ABI["matches"].items():
            blocks = [dict(off=a, size=n) for a, n in row["spans"]]
            for field, image in (("source_entry", source), ("entry", self.ap)):
                pc = int(row[field], 16)
                fn = {"addr": row[field], "block_offs": blocks}
                found = fingerprint(fn, image, md, pc - image_offset(pc))
                self.assertIsNotNone(found, (name, field))
                self.assertEqual(found["sha256"], row["thumb_sha256"], (name, field))
        for name, row in ABI["direct_calls"].items():
            pc = int(row["caller"], 16)
            offset = image_offset(pc)
            call, = md.disasm(self.ap[offset:offset + 4], pc)
            self.assertEqual((call.mnemonic, call.operands[0].imm), ("bl", int(row["entry"], 16)), name)
