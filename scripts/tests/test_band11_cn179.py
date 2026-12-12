"""Offline checks for selecting the CN .179 image before device creation."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'emu'))
import band11_smoke as smoke


class FirmwareSelection(unittest.TestCase):
    def test_cn_requires_exact_library_entry(self):
        cn = 'miwear.watch.q66cn_v4.100.179_full_a93678a9'
        tc = smoke.FIRMWARE['179']
        self.assertEqual(smoke.select_firmware('179', 'tc', tc + '\n' + cn), tc)
        self.assertEqual(smoke.select_firmware('179', 'cn', tc + '\n' + cn), cn)
        for listing in ('', tc, cn + '-copy', 'description ' + cn):
            self.assertIsNone(smoke.select_firmware('179', 'cn', listing))

    def test_reject_missing_or_modified_ap(self):
        with tempfile.TemporaryDirectory() as tmp:
            ap = Path(tmp) / 'vela_ap.bin'
            data = b'synthetic AP image'
            digest = hashlib.sha256(data).hexdigest()
            with self.assertRaises(FileNotFoundError):
                smoke.verify_ap(ap, digest)
            ap.write_bytes(data)
            smoke.verify_ap(ap, digest)
            ap.write_bytes(data + b'!')
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                smoke.verify_ap(ap, digest)


if __name__ == '__main__':
    unittest.main()
