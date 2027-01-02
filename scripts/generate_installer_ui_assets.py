#!/usr/bin/env python3
"""Generate LVGL status-card image .bin assets for production installers.

Reads the pinned RGBA8 PNGs from watchfaces/canopus-installer/assets/ and writes
status_idle.bin, status_ok.bin, status_warn.bin, and status_err.bin for either
wide (138x145) or narrow (92x97) watchface panels using only Python's standard
library. Supports LVGL v9 (0x19 header) and LVGL v8 ARGB8888 (lv_img_header_t).
"""
from __future__ import annotations

import argparse
from pathlib import Path
import struct
import tomllib
import zlib

ROOT = Path(__file__).resolve().parents[1]
ASSETS_DIR = ROOT / "watchfaces/canopus-installer/assets"
V9_HEADER = struct.Struct("<BBHHHHH")
V9_MAGIC = 0x19
V9_ARGB8888 = 0x10
V8_HEADER = struct.Struct("<I")
V8_TRUE_COLOR_ALPHA = 5
CANVAS_SIZE = (138, 145)

ASSET_SOURCES = (
    ("status_idle.bin", "status-not-installed.png"),
    ("status_ok.bin", "status-running.png"),
    ("status_warn.bin", "status-config-error.png"),
    ("status_err.bin", "status-unresponsive.png"),
)
ASSET_NAMES = tuple(name for name, _ in ASSET_SOURCES)

VARIANTS = {
    "wide": CANVAS_SIZE,
    "narrow": (92, 97),
    # Band 9 (192x490): the status card is 176 wide, so the art has to be
    # resampled here — the firmware has no image scaler for v8 ARGB8888.
    "band9": (56, 60),
}


def canopus_version() -> str:
    cargo = tomllib.loads((ROOT / "Cargo.toml").read_text(encoding="utf-8"))
    version = cargo.get("workspace", {}).get("package", {}).get("version")
    if not isinstance(version, str) or not version:
        raise ValueError("Cargo.toml missing workspace.package.version")
    return version


def pad_to_canvas(src_w: int, src_h: int, rgba: bytes, dst_w: int, dst_h: int) -> tuple[int, int, bytes]:
    if (src_w, src_h) == (dst_w, dst_h):
        return src_w, src_h, rgba
    if src_w > dst_w or src_h > dst_h:
        return src_w, src_h, rgba
    x_ofs = (dst_w - src_w) // 2
    y_ofs = (dst_h - src_h) // 2
    out = bytearray(dst_w * dst_h * 4)
    row_bytes = src_w * 4
    for y in range(src_h):
        src_off = y * row_bytes
        dst_off = ((y + y_ofs) * dst_w + x_ofs) * 4
        out[dst_off : dst_off + row_bytes] = rgba[src_off : src_off + row_bytes]
    return dst_w, dst_h, bytes(out)


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    da, db, dc = abs(p - a), abs(p - b), abs(p - c)
    if da <= db and da <= dc:
        return a
    return b if db <= dc else c


def read_png_rgba(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG")
    pos, idat, dims = 8, bytearray(), None
    while pos < len(data):
        (length,) = struct.unpack_from(">I", data, pos)
        kind = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        (crc,) = struct.unpack_from(">I", data, pos + 8 + length)
        if zlib.crc32(kind + body) != crc:
            raise ValueError(f"{path}: PNG CRC mismatch")
        if kind == b"IHDR":
            w, h, depth, color, comp, filt, interlace = struct.unpack(">IIBBBBB", body)
            if (depth, color, comp, filt, interlace) != (8, 6, 0, 0, 0):
                raise ValueError(f"{path}: expected noninterlaced RGBA8")
            dims = (w, h)
        elif kind == b"IDAT":
            idat.extend(body)
        elif kind == b"IEND":
            break
        pos += length + 12
    if dims is None:
        raise ValueError(f"{path}: missing IHDR")
    w, h = dims
    stride = w * 4
    raw = zlib.decompress(idat)
    if len(raw) != h * (stride + 1):
        raise ValueError(f"{path}: unexpected scanline length")
    out = bytearray()
    prev = bytearray(stride)
    for y in range(h):
        base = y * (stride + 1)
        mode = raw[base]
        row = bytearray(raw[base + 1 : base + 1 + stride])
        if mode == 1:
            for i in range(4, stride):
                row[i] = (row[i] + row[i - 4]) & 0xFF
        elif mode == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif mode == 3:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif mode == 4:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i]
                c = prev[i - 4] if i >= 4 else 0
                row[i] = (row[i] + _paeth(a, b, c)) & 0xFF
        elif mode != 0:
            raise ValueError(f"{path}: unknown PNG filter {mode}")
        out.extend(row)
        prev = row
    return w, h, bytes(out)


def resize_rgba(src_w: int, src_h: int, rgba: bytes, dst_w: int, dst_h: int) -> bytes:
    """Area-averaged downscale in premultiplied alpha space."""
    if (src_w, src_h) == (dst_w, dst_h):
        return rgba
    scale_x = src_w / dst_w
    scale_y = src_h / dst_h
    out = bytearray(dst_w * dst_h * 4)
    for dy in range(dst_h):
        y0 = dy * scale_y
        y1 = (dy + 1) * scale_y
        sy0 = int(y0)
        sy1 = min(src_h, int(y1) + (1 if y1 > int(y1) else 0))
        y_weights = []
        for sy in range(sy0, sy1):
            wy = min(sy + 1.0, y1) - max(float(sy), y0)
            if wy > 0.0:
                y_weights.append((sy, wy))
        for dx in range(dst_w):
            x0 = dx * scale_x
            x1 = (dx + 1) * scale_x
            sx0 = int(x0)
            sx1 = min(src_w, int(x1) + (1 if x1 > int(x1) else 0))
            pr = pg = pb = pa = total = 0.0
            for sy, wy in y_weights:
                row_off = sy * src_w * 4
                for sx in range(sx0, sx1):
                    wx = min(sx + 1.0, x1) - max(float(sx), x0)
                    if wx <= 0.0:
                        continue
                    w = wx * wy
                    idx = row_off + sx * 4
                    a = rgba[idx + 3] / 255.0
                    wa = w * a
                    pr += rgba[idx] * wa
                    pg += rgba[idx + 1] * wa
                    pb += rgba[idx + 2] * wa
                    pa += wa
                    total += w
            dst_idx = (dy * dst_w + dx) * 4
            if pa > 1e-6:
                out[dst_idx] = min(255, int(round(pr / pa)))
                out[dst_idx + 1] = min(255, int(round(pg / pa)))
                out[dst_idx + 2] = min(255, int(round(pb / pa)))
                out[dst_idx + 3] = min(255, int(round((pa / total) * 255.0)))
    return bytes(out)


def _rgba_to_bgra(rgba: bytes) -> bytes:
    bgra = bytearray(rgba)
    bgra[0::4], bgra[2::4] = rgba[2::4], rgba[0::4]
    return bytes(bgra)


def encode_lvgl_v9(width: int, height: int, rgba: bytes) -> bytes:
    return V9_HEADER.pack(V9_MAGIC, V9_ARGB8888, 0, width, height, width * 4, 0) + _rgba_to_bgra(rgba)


def encode_lvgl_v8_argb8888(width: int, height: int, rgba: bytes) -> bytes:
    header = V8_TRUE_COLOR_ALPHA | (width << 10) | (height << 21)
    return V8_HEADER.pack(header) + _rgba_to_bgra(rgba)



def encode_lvgl_v8_rgb565_alpha(width: int, height: int, rgba: bytes) -> bytes:
    """LVGL v8 TRUE_COLOR_ALPHA for the 3.1.35 GPU: u16 RGB565 + u8 alpha.

    Mirrors convert_manager_icon.py --rgb565, which is what this target's
    launcher icon goes through. Four-byte ARGB8888 is decoded with the wrong
    stride here and renders as colour noise.
    """
    out = bytearray()
    for i in range(0, len(rgba), 4):
        red, green, blue, alpha = rgba[i:i + 4]
        value = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
        out += struct.pack("<HB", value, alpha)
    header = V8_TRUE_COLOR_ALPHA | (width << 10) | (height << 21)
    return V8_HEADER.pack(header) + bytes(out)


IMAGE_ENCODERS = {
    "v9": encode_lvgl_v9,
    "v8-argb8888": encode_lvgl_v8_argb8888,
    "v8-rgb565-alpha": encode_lvgl_v8_rgb565_alpha,
}


def generate_assets(variant: str, image_format: str = "v9") -> dict[str, bytes]:
    if variant not in VARIANTS:
        raise ValueError(f"unsupported variant: {variant}")
    encoder = IMAGE_ENCODERS.get(image_format)
    if encoder is None:
        raise ValueError(f"unsupported image format: {image_format}")
    dst_w, dst_h = VARIANTS[variant]
    result: dict[str, bytes] = {}
    for out_name, src_name in ASSET_SOURCES:
        src_w, src_h, rgba = read_png_rgba(ASSETS_DIR / src_name)
        src_w, src_h, rgba = pad_to_canvas(src_w, src_h, rgba, *CANVAS_SIZE)
        scaled = resize_rgba(src_w, src_h, rgba, dst_w, dst_h)
        result[out_name] = encoder(dst_w, dst_h, scaled)
    return result


def write_assets(variant: str, out_dir: Path, image_format: str = "v9") -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    for name, payload in generate_assets(variant, image_format).items():
        (out_dir / name).write_bytes(payload)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--variant", required=True, choices=sorted(VARIANTS))
    parser.add_argument("--format", default="v9", choices=sorted(IMAGE_ENCODERS))
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args()
    write_assets(args.variant, args.output_dir, args.format)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
