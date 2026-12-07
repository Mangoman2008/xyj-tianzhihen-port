#!/usr/bin/env python3
"""最小 resources.arsc 反解，验证 mkresources.py。"""
import struct
import sys


def read_pool(buf, off):
    typ, hs, size, count, styles, flags, strings_start, styles_start = struct.unpack_from('<HHIIIIII', buf, off)
    assert typ == 1, hex(typ)
    utf8 = bool(flags & 0x100)
    offsets = struct.unpack_from('<%dI' % count, buf, off + hs)
    base = off + strings_start
    out = []
    for o in offsets:
        p = base + o
        if utf8:
            n = buf[p]; p += 1
            if n & 0x80:
                p += 1
            n2 = buf[p]; p += 1
            if n2 & 0x80:
                p += 1
            out.append(buf[p:p + n2].decode('utf-8'))
        else:
            n = struct.unpack_from('<H', buf, p)[0]; p += 2
            if n & 0x8000:
                p += 2
            out.append(buf[p:p + n * 2].decode('utf-16-le'))
    return out, size


def main(path):
    buf = open(path, 'rb').read()
    typ, hs, total, pkgs = struct.unpack_from('<HHII', buf, 0)
    print('table', hex(typ), 'size', total, 'packages', pkgs, 'actual', len(buf))
    pos = hs
    pool, n = read_pool(buf, pos); pos += n
    print('global pool', pool)
    ptyp, phs, psize, pid = struct.unpack_from('<HHII', buf, pos)
    name = buf[pos + 12:pos + 12 + 256].decode('utf-16-le').rstrip('\0')
    type_off, last_type, key_off, last_key, type_id_off = struct.unpack_from('<IIIII', buf, pos + 268)
    print('package', hex(ptyp), 'id', hex(pid), 'name', name, 'size', psize, 'typeOff', type_off, 'keyOff', key_off)
    types, n = read_pool(buf, pos + type_off)
    keys, n2 = read_pool(buf, pos + key_off)
    print('types', types, 'keys', keys)
    p = pos + 288
    while p < pos + psize:
        ctyp, chs, csize = struct.unpack_from('<HHI', buf, p)
        if ctyp == 0x0202:
            tid, res0, res1, count = struct.unpack_from('<BBHI', buf, p + 8)
            flags = struct.unpack_from('<I', buf, p + 16)[0] if count else 0
            print('typespec id', tid, 'count', count, 'flags', hex(flags))
        elif ctyp == 0x0201:
            tid, cflags, reserved, count, entries_start = struct.unpack_from('<BBHII', buf, p + 8)
            config_size = struct.unpack_from('<I', buf, p + 20)[0]
            density = struct.unpack_from('<H', buf, p + 20 + 14)[0]
            print('type id', tid, 'count', count, 'entriesStart', entries_start, 'configSize', config_size, 'density', density)
            for i in range(count):
                eoff = struct.unpack_from('<I', buf, p + chs + i * 4)[0]
                e = p + entries_start + eoff
                esize, eflags, key = struct.unpack_from('<HHI', buf, e)
                vsize, res0, dtype, data = struct.unpack_from('<HBBI', buf, e + esize)
                print('  entry', i, 'id=0x%08x' % ((pid << 24) | (tid << 16) | i),
                      'key', keys[key], 'type', hex(dtype), 'data', data, pool[data] if dtype == 3 else '')
        p += csize
        if csize == 0:
            break


if __name__ == '__main__':
    main(sys.argv[1])
