#!/usr/bin/env python3
"""手写最小 resources.arsc + mipmap 图标（没有 aapt2）。

只有一条资源：0x7f010000 = mipmap/ic_launcher，两个 density 版本：
  res/mipmap-hdpi/ic_launcher.png      (72x72, density 240)
  res/mipmap-xxxhdpi/ic_launcher.png   (192x192, density 640)
manifest 里 android:icon 引用 0x7f010000。
"""
import os
import struct
import sys

from PIL import Image

PKG = 'com.xyj.tianzhihen'
RES_ID = 0x7f010000
PATHS = ['res/mipmap-hdpi/ic_launcher.png', 'res/mipmap-xxxhdpi/ic_launcher.png']
DENSITIES = [240, 640]


def pad4(data):
    return data + b'\x00' * ((4 - len(data) % 4) % 4)


def string_pool(strings):
    """UTF-8 ResStringPool（无 style）。"""
    offsets = []
    data = bytearray()
    for text in strings:
        offsets.append(len(data))
        raw = text.encode('utf-8')
        # UTF-16 length + UTF-8 length（都按 1 字节处理，路径/类型名都短）
        data += struct.pack('<BB', len(text), len(raw)) + raw + b'\x00'
    while len(data) % 4:
        data += b'\x00'
    count = len(strings)
    strings_start = 28 + 4 * count
    size = strings_start + len(data)
    header = struct.pack('<HHIIIIII', 0x0001, 28, size, count, 0, 0x100, strings_start, 0)
    return header + b''.join(struct.pack('<I', o) for o in offsets) + bytes(data)


def res_table(pkg):
    global_pool = string_pool(PATHS)
    type_pool = string_pool(['mipmap'])
    key_pool = string_pool(['ic_launcher'])

    type_spec = struct.pack('<HHIBBHI', 0x0202, 16, 20, 1, 0, 0, 1) + struct.pack('<I', 0x1000)

    types = b''
    for index, (path, density) in enumerate(zip(PATHS, DENSITIES)):
        config = bytearray(64)
        struct.pack_into('<I', config, 0, 64)
        struct.pack_into('<H', config, 14, density)
        entry = struct.pack('<HHI', 8, 0, 0) + struct.pack('<HBBI', 8, 0, 0x03, index)
        entries_start = 20 + 64 + 4
        size = entries_start + len(entry)
        types += struct.pack('<HHIBBHII', 0x0201, 84, size, 1, 0, 0, 1, entries_start)
        types += bytes(config)
        types += struct.pack('<I', 0)
        types += entry

    name = pkg.encode('utf-16-le')
    name += b'\x00' * (256 - len(name))
    type_strings_off = 288
    key_strings_off = 288 + len(type_pool)
    # ResTable_package: header(8) + id(4) + name(256) + typeStrings/lastPublicType/keyStrings/lastPublicKey/typeIdOffset(20)
    body = struct.pack('<I', 0x7f) + name + struct.pack('<IIIII', type_strings_off, 1, key_strings_off, 1, 0)
    package_size = 288 + len(type_pool) + len(key_pool) + len(type_spec) + len(types)
    package = struct.pack('<HHI', 0x0200, 288, package_size) + body + type_pool + key_pool + type_spec + types

    table = global_pool + package
    return struct.pack('<HHII', 0x0002, 12, 12 + len(table), 1) + table


def main(out_dir, icon_path):
    res_hdpi = os.path.join(out_dir, 'res', 'mipmap-hdpi')
    res_xxx = os.path.join(out_dir, 'res', 'mipmap-xxxhdpi')
    os.makedirs(res_hdpi, exist_ok=True)
    os.makedirs(res_xxx, exist_ok=True)
    image = Image.open(icon_path).convert('RGBA')
    image.resize((72, 72), Image.LANCZOS).save(os.path.join(res_hdpi, 'ic_launcher.png'), optimize=True)
    image.resize((192, 192), Image.LANCZOS).save(os.path.join(res_xxx, 'ic_launcher.png'), optimize=True)
    data = res_table(PKG)
    with open(os.path.join(out_dir, 'resources.arsc'), 'wb') as f:
        f.write(data)
    print('resources.arsc:', len(data), 'bytes; icon 72/192; id=0x%08x' % RES_ID)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
