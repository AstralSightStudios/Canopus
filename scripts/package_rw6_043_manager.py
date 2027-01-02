#!/usr/bin/env python3
"""Build a single-style P65 Canopus Manager watchface, not a .canopus module.

Container layout reference: https://github.com/aadct/vela-band-facekit
P65 3.100.043 uses 0x410 indexed previews with 256 BGRA palette entries.
"""
from pathlib import Path
import struct
import subprocess
import argparse
from PIL import Image, ImageDraw, ImageFont
import build_rw6_043 as installer
from build_rw6_043 import TARGET, SUP, META

FACE_ID = '000000000043'
SIZE = (432, 514)
ASSETS = ['manager_icon.bin', 'canopus_i18n.bin', 'status_idle.bin', 'status_ok.bin',
          'status_warn.bin', 'status_err.bin']


def preview(icon):
    w, h = struct.unpack_from('<HH', icon, 4)
    logo = Image.frombytes('RGBA', (w, h), icon[12:], 'raw', 'BGRA')
    im = Image.new('RGB', SIZE, '#090e1c')
    draw = ImageDraw.Draw(im)
    for radius in range(215, 0, -1):
        t = (1 - radius / 215) ** 2
        draw.ellipse((216-radius, 166-radius, 216+radius, 166+radius),
                     fill=(9+int(21*t), 14+int(65*t), 28+int(129*t)))
    im.paste(logo, ((432-w)//2, 160-h//2), logo)
    for text, y, size, color in [('CANOPUS', 266, 43, 'white'), ('Module Manager', 314, 22, '#afc9e9'),
                                 ('RW6  /  3.100.043', 410, 18, '#91caff')]:
        font = ImageFont.truetype('DejaVuSans-Bold.ttf', size)
        draw.text((216, y), text, fill=color, anchor='mm', font=font)
    draw.line((182, 365, 250, 365), fill='#509dff', width=3)
    return im


def encode_preview(im):
    indexed = im.quantize(255, dither=Image.Dither.NONE)
    colors = bytes(indexed.getpalette()).ljust(765, b'\0')
    raw = bytes(4) + b''.join(colors[i:i+3][::-1] + b'\xff' for i in range(0,765,3))
    raw += bytes(v+1 for v in indexed.tobytes())
    stream = bytearray(struct.pack('<II', 0x5aa521e0, len(raw)*16+1))
    i = 0
    while i < len(raw):
        end = min(i+127, len(raw))
        j = i+1
        while j < end and raw[j] == raw[i]:
            j += 1
        if j-i > 1:
            stream.extend((j-i, raw[i]))
        else:
            while j < end and raw[j:j+1] != raw[j+1:j+2]:
                j += 1
            stream.append(128+j-i)
            stream.extend(raw[i:j])
        i = j
    return struct.pack('<IHHI', 0x410, *SIZE, len(stream)) + stream


def package(files, image):
    # P65 protocol 0x0800: 168 byte header, 88 byte section directory,
    # 72 byte style metadata. Section 0 references the first section 5 file.
    table = 328
    result = bytearray(table + 16*(1+len(files)))
    # Same face ID, newer container version for AstroBox in-place updates.
    struct.pack_into('<II', result, 0, 0x1234a55a, installer.FACE_VERSION)
    struct.pack_into('<II', result, 16, 0x800, 0x10000)
    struct.pack_into('<HH', result, 28, 1, 0x20)
    struct.pack_into('<64s64s', result, 40, FACE_ID.encode(), b'Canopus')
    struct.pack_into('<64s', result, 256, b'Canopus')
    cursor = table
    for section in range(10):
        count = {0:1, 5:len(files)}.get(section, 0)
        struct.pack_into('<II', result, 176+8*section, count, cursor)
        cursor += count*16
    def add(index, key, data):
        struct.pack_into('<4I', result, table+16*index, key, 0, len(result), len(data))
        result.extend(data)
        result.extend(bytes(-len(result) % 4))
    add(0, 0, struct.pack('<4I', 0x05000000, 0, 0, 0))
    for i, (name, data) in enumerate(files.items()):
        path = ('lua/'+name).encode('ascii')
        if len(path)>255 or len(data)>=1<<24:
            raise ValueError(name)
        add(i+1, 0x05000000+i, struct.pack('<I16x', len(path)<<24 | len(data))+path+data)
    struct.pack_into('<I', result, 32, len(result))
    struct.pack_into('<II', result, 168, 0x80000000, len(result))
    result.extend(encode_preview(image))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    root = installer.FACE
    elf = (root/SUP).read_bytes()
    if not 512 <= len(elf) <= 139264 or installer.profile(elf) != (root/META).read_bytes():
        raise ValueError('invalid Supervisor or mismatched CNS1 profile')
    files = {'main.lua': (root/'main.lua').read_bytes()}
    if files['main.lua'] != installer.render() or elf != (installer.BUILD/'canopus_supervisor.elf').read_bytes():
        raise ValueError('stale .043 artifacts: rebuild Supervisor before packaging')
    files.update({name:(root/name).read_bytes() for name in [META, SUP, *ASSETS]})
    subprocess.run(['luac', '-p', '-'], input=files['main.lua'], check=True)
    image = preview(files['manager_icon.bin'])
    data = package(files, image)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)
    image.save(args.output.with_suffix('.png'))
    print(args.output, len(data), 'bytes', len(files), 'files')


if __name__ == '__main__':
    main()
