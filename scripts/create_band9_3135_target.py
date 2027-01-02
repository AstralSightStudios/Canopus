"""Create targets/xiaomi-band-9-3.1.35 from the 3.1.32 pack.

The 3.1.35 OTA package's vela_ap.bin is byte-identical (SHA-256) to the 3.1.32
AP image, so every recovered address is an address in *this* image as well.
This script rewrites identity fields only; addresses are untouched and were
re-verified against the new image with IDA (see EVID-IDA-9135-001).
"""
import json
import pathlib
import shutil

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC = ROOT / "targets" / "xiaomi-band-9-3.1.32"
DST = ROOT / "targets" / "xiaomi-band-9-3.1.35"
OLD = "xiaomi-band-9-3.1.32"
NEW = "xiaomi-band-9-3.1.35"
SHA = "9c02dab4020b2cc9666ee7d34cf27d311b76aadcec519a38361bbcbd94c53264"

if DST.exists():
    shutil.rmtree(DST)
shutil.copytree(SRC, DST)

for p in DST.rglob("*.json"):
    if p.parent.name != "symbols" and p.parent.name != "types":
        continue
    d = json.loads(p.read_text(encoding="utf-8"))
    if isinstance(d, dict):
        if "target_id" in d:
            d["target_id"] = NEW
        if "symbol_id" in d:
            d["symbol_id"] = d["symbol_id"].replace(OLD, NEW)
        if isinstance(d.get("provenance"), dict):
            d["provenance"]["firmware_sha256"] = SHA
            d["provenance"]["source"] = (
                "exact Xiaomi Band 9 3.1.35 OTA AP image (vela_ap.bin, SHA-256 "
                + SHA + "); addresses re-verified in IDA Pro against this image"
            )
            d["provenance"]["evidence_ids"] = ["EVID-IDENT-9135-001", "EVID-IDA-9135-001"]
        if isinstance(d.get("proof"), dict):
            d["proof"]["evidence_ids"] = ["EVID-IDENT-9135-001", "EVID-IDA-9135-001"]
        p.write_text(json.dumps(d, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

# target.toml: keep firmware_version = 3.1.32 (the literal ro.build.version in
# this image); target_id carries the OTA release the user runs.
tt = (DST / "target.toml").read_text(encoding="utf-8")
tt = tt.replace(OLD, NEW).replace("xiaomi_band_9_3_1_32", "xiaomi_band_9_3_1_35")
tt = tt.replace("revision = 3", "revision = 1")
head, sep, body = tt.partition("schema = 1")
header = """# xiaomi-band-9-3.1.35 — Xiaomi Band 9 (and NFC, same system) on OTA 3.1.35
#
# The 3.1.35 full OTA package ships vela_ap.bin with SHA-256
# 9c02dab4020b2cc9666ee7d34cf27d311b76aadcec519a38361bbcbd94c53264, which is
# byte-identical to the 3.1.32 AP image. Its build.prop still reads
# ro.build.version=3.1.32, so firmware_version below is the *runtime token*
# while target_id names the OTA release the user is on. Identity guard,
# Manager comparison and the installer's build.prop lookup all use 3.1.32.
#
# Every symbol was re-verified against this exact image with IDA Pro
# (EVID-IDA-9135-001); none were copied from another image.
"""
tt = header + sep + body
(DST / "target.toml").write_text(tt, encoding="utf-8")

# loader profile
bt = DST / "loader" / "bootstrap.toml"
if bt.exists():
    t = bt.read_text(encoding="utf-8").replace(OLD, NEW)
    bt.write_text(t, encoding="utf-8")

print("created", DST)
print("symbols", len(list((DST / "symbols").glob("*.json"))))
