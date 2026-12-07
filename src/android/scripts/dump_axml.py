#!/usr/bin/env python3
"""极简 AXML 反解：只打印包名/uses-sdk/activity 和关键属性，用来检查 mkmanifest.py 的产物。
不依赖 aapt2（这台机器跑不了 x86_64 的 aapt2）。"""
import struct
import sys

RES_XML_TYPE = 0x0003
RES_STRING_POOL_TYPE = 0x0001
RES_XML_RESOURCE_MAP_TYPE = 0x0180
RES_XML_START_EL = 0x0102
RES_XML_END_EL = 0x0103
RES_XML_START_NS = 0x0100

ANDROID_NS = "http://schemas.android.com/apk/res/android"
ATTR = {
    0x01010001: 'label', 0x01010003: 'name', 0x01010010: 'exported',
    0x0101001e: 'screenOrientation', 0x0101001f: 'configChanges',
    0x0101020c: 'minSdkVersion', 0x0101021b: 'versionCode',
    0x0101021c: 'versionName', 0x01010270: 'targetSdkVersion',
    0x010102d3: 'hardwareAccelerated', 0x010104ec: 'usesCleartextTraffic',
}
TYPES = {0x03: 'str', 0x10: 'int', 0x12: 'bool', 0x01: 'ref'}


def parse_string_pool(buf, off):
    typ, hs, size, count, style_count, flags, strings_start, styles_start = struct.unpack_from('<HHIIIIII', buf, off)
    assert typ == RES_STRING_POOL_TYPE, hex(typ)
    utf8 = bool(flags & 0x100)
    offs = struct.unpack_from('<%dI' % count, buf, off + hs)
    base = off + strings_start
    out = []
    for o in offs:
        p = base + o
        if utf8:
            n = buf[p]; p += 1
            if n & 0x80:
                n = ((n & 0x7f) << 8) | buf[p]; p += 1
            n2 = buf[p]; p += 1
            if n2 & 0x80:
                p += 1
            out.append(buf[p:p + n].decode('utf-8', 'replace'))
        else:
            n = struct.unpack_from('<H', buf, p)[0]; p += 2
            if n & 0x8000:
                n = ((n & 0x7fff) << 16) | struct.unpack_from('<H', buf, p)[0]; p += 2
            out.append(buf[p:p + n * 2].decode('utf-16-le', 'replace'))
    return out


def main(path):
    buf = open(path, 'rb').read()
    assert struct.unpack_from('<H', buf, 0)[0] == RES_XML_TYPE
    off = struct.unpack_from('<I', buf, 4)[0]
    total = struct.unpack_from('<I', buf, 4)[0]  # header size 8
    size = struct.unpack_from('<I', buf, 4)[0]
    strings = []
    resmap = []
    pos = 8
    while pos < len(buf):
        typ, hs, csize = struct.unpack_from('<HHI', buf, pos)
        if typ == RES_STRING_POOL_TYPE:
            strings = parse_string_pool(buf, pos)
        elif typ == RES_XML_RESOURCE_MAP_TYPE:
            n = (csize - hs) // 4
            resmap = list(struct.unpack_from('<%dI' % n, buf, pos + hs))
        elif typ == RES_XML_START_EL:
            ns_idx, name_idx, attr_start, attr_size, attr_count = struct.unpack_from('<IIHHH', buf, pos + hs)
            name = strings[name_idx] if name_idx < len(strings) else '?'
            attrs = []
            for i in range(attr_count):
                a = pos + hs + attr_start + i * attr_size
                ans, anm, raw, vsize, res0, dtype, data = struct.unpack_from('<IIIHBBI', buf, a)
                aname = ATTR.get(resmap[anm] if anm < len(resmap) else 0, strings[anm] if anm < len(strings) else '?')
                if dtype == 0x03:
                    val = strings[data] if data < len(strings) else '?'
                elif dtype == 0x12:
                    val = 'true' if data else 'false'
                else:
                    val = str(data)
                attrs.append('%s=%s' % (aname, val))
            if name in ('manifest', 'uses-sdk', 'application', 'activity', 'uses-permission'):
                print('<%s %s>' % (name, ' '.join(attrs)))
        elif typ == RES_XML_END_EL:
            pass
        pos += csize
        if csize == 0:
            break


if __name__ == '__main__':
    main(sys.argv[1])
