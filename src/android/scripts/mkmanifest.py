#!/usr/bin/env python3
"""无 aapt 的二进制 AndroidManifest(AXML) 生成器。

APK 里没有 resources.arsc、没有图标，所有 label 都是字面字符串；属性 ID 用
AOSP 的 android.R.attr 编号（见下表），Android 按 resource map 解析。
这个格式与 android-gxiptv/axml.py 相同，那个工程用它打过能在真机安装的包。
"""
import struct
import sys

RES_XML_TYPE = 0x0003
RES_STRING_POOL_TYPE = 0x0001
RES_XML_RESOURCE_MAP_TYPE = 0x0180
RES_XML_START_NS = 0x0100
RES_XML_END_NS = 0x0101
RES_XML_START_EL = 0x0102
RES_XML_END_EL = 0x0103
TYPE_REFERENCE, TYPE_STRING, TYPE_INT_DEC, TYPE_INT_BOOLEAN = 0x01, 0x03, 0x10, 0x12

ANDROID_NS = "http://schemas.android.com/apk/res/android"
RES_ID = {
    'theme': 0x01010000,
    'label': 0x01010001,
    'icon': 0x01010002,
    'roundIcon': 0x0101052c,
    'name': 0x01010003,
    'exported': 0x01010010,
    'screenOrientation': 0x0101001e,
    'configChanges': 0x0101001f,
    'minSdkVersion': 0x0101020c,
    'versionCode': 0x0101021b,
    'versionName': 0x0101021c,
    'targetSdkVersion': 0x01010270,
    'hardwareAccelerated': 0x010102d3,
    'usesCleartextTraffic': 0x010104ec,
    'windowSoftInputMode': 0x0101022b,
    'resizeableActivity': 0x010104f6,
}


class Pool:
    def __init__(self):
        self.items, self.index = [], {}

    def add(self, s):
        if s not in self.index:
            self.index[s] = len(self.items)
            self.items.append(s)
        return self.index[s]


def _pool_chunk(strings):
    data, offsets = bytearray(), []
    for s in strings:
        offsets.append(len(data))
        b = s.encode('utf-16-le')
        data += struct.pack('<H', len(b) // 2) + b + b'\x00\x00'
    while len(data) % 4:
        data += b'\x00'
    hs = 28
    ss = hs + 4 * len(strings)
    size = ss + len(data)
    out = struct.pack('<HHIIIIII', RES_STRING_POOL_TYPE, hs, size, len(strings), 0, 0, ss, 0)
    out += b''.join(struct.pack('<I', o) for o in offsets)
    return out + bytes(data)


def _resmap_chunk(ids):
    size = 8 + 4 * len(ids)
    return struct.pack('<HHI', RES_XML_RESOURCE_MAP_TYPE, 8, size) + b''.join(struct.pack('<I', i) for i in ids)


def build(pkg, version_code, version_name, label, activities,
          minsdk=28, targetsdk=28, permissions=()):
    """activities: [(class_name, exported, landscape, config_changes)]"""
    pool = Pool()
    pool.add(ANDROID_NS)
    ns = pool.index[ANDROID_NS]
    used = {}

    def attr(name, raw, dtype, data):
        idx = pool.add(name)
        if name in RES_ID:
            used[idx] = RES_ID[name]
        return (ns, idx, (pool.add(raw) if raw is not None else 0xFFFFFFFF), dtype, data)

    def start(name, attrs):
        body = struct.pack('<IIHHHHHH', 0xFFFFFFFF, pool.add(name), 20, 20, len(attrs), 0, 0, 0)
        for (ans, anm, raw, dt, dv) in attrs:
            body += struct.pack('<IIIHBBI', ans, anm, raw, 8, 0, dt, dv)
        return struct.pack('<HHIII', RES_XML_START_EL, 16, 16 + len(body), 1, 0xFFFFFFFF) + body

    def end(name):
        return struct.pack('<HHIII', RES_XML_END_EL, 16, 24, 1, 0xFFFFFFFF) + \
            struct.pack('<II', 0xFFFFFFFF, pool.add(name))

    def start_ns():
        return struct.pack('<HHIII', RES_XML_START_NS, 16, 24, 1, 0xFFFFFFFF) + \
            struct.pack('<II', pool.add('android'), pool.add(ANDROID_NS))

    def end_ns():
        return struct.pack('<HHIII', RES_XML_END_NS, 16, 24, 1, 0xFFFFFFFF) + \
            struct.pack('<II', pool.add('android'), pool.add(ANDROID_NS))

    n = [start_ns()]
    n.append(start('manifest', [
        (0xFFFFFFFF, pool.add('package'), pool.add(pkg), TYPE_STRING, pool.add(pkg)),
        attr('versionCode', str(version_code), TYPE_INT_DEC, version_code),
        attr('versionName', version_name, TYPE_STRING, pool.add(version_name)),
    ]))
    n.append(start('uses-sdk', [
        attr('minSdkVersion', str(minsdk), TYPE_INT_DEC, minsdk),
        attr('targetSdkVersion', str(targetsdk), TYPE_INT_DEC, targetsdk),
    ]))
    n.append(end('uses-sdk'))

    for p in permissions:
        n.append(start('uses-permission', [attr('name', p, TYPE_STRING, pool.add(p))]))
        n.append(end('uses-permission'))

    app_attrs = [
        # 0x7f010000 = mipmap/ic_launcher，见 android/scripts/mkresources.py
        attr('icon', '@mipmap/ic_launcher', TYPE_REFERENCE, 0x7F010000),
        attr('roundIcon', '@mipmap/ic_launcher', TYPE_REFERENCE, 0x7F010000),
        attr('label', label, TYPE_STRING, pool.add(label)),
        attr('hardwareAccelerated', 'true', TYPE_INT_BOOLEAN, 0xFFFFFFFF),
        attr('usesCleartextTraffic', 'true', TYPE_INT_BOOLEAN, 0xFFFFFFFF),
    ]
    n.append(start('application', app_attrs))

    for class_name, exported, landscape, config_changes in activities:
        act_attrs = [
            attr('name', class_name, TYPE_STRING, pool.add(class_name)),
            attr('exported', 'true' if exported else 'false', TYPE_INT_BOOLEAN,
                 0xFFFFFFFF if exported else 0),
        ]
        if landscape:
            # 1.0.0 能跑的固定横屏；sensorLandscape(6) 在这台兼容层上不强制旋转
            act_attrs.append(attr('screenOrientation', 'landscape', TYPE_INT_DEC, 0))
        if config_changes:
            act_attrs.append(attr('configChanges', 'config', TYPE_INT_DEC, config_changes))
        # SOFT_INPUT_ADJUST_NOTHING = 0x30（不是 0x10；0x10 是 adjustResize，会缩小窗口）
        act_attrs.append(attr('windowSoftInputMode', 'adjustNothing', TYPE_INT_DEC, 0x30))
        n.append(start('activity', act_attrs))
        if exported:
            n.append(start('intent-filter', []))
            n.append(start('action', [attr('name', 'android.intent.action.MAIN',
                                          TYPE_STRING, pool.add('android.intent.action.MAIN'))]))
            n.append(end('action'))
            n.append(start('category', [attr('name', 'android.intent.category.LAUNCHER',
                                            TYPE_STRING, pool.add('android.intent.category.LAUNCHER'))]))
            n.append(end('category'))
            n.append(end('intent-filter'))
        n.append(end('activity'))

    n.append(end('application'))
    n.append(end('manifest'))
    n.append(end_ns())

    body = b''.join(n)
    ids = [used.get(i, 0) for i in range(len(pool.items))]
    pool_bytes = _pool_chunk(pool.items)
    map_bytes = _resmap_chunk(ids)
    total = 8 + len(pool_bytes) + len(map_bytes) + len(body)
    return struct.pack('<HHI', RES_XML_TYPE, 8, total) + pool_bytes + map_bytes + body


if __name__ == '__main__':
    out = sys.argv[1]
    pkg = sys.argv[2]
    label = sys.argv[3]
    code = int(sys.argv[4])
    ver = sys.argv[5]
    # orientation(0x80) | keyboardHidden(0x20) | keyboard(0x10) | screenSize(0x400) |
    # screenLayout(0x100) | uiMode(0x200)
    CONFIG = 0x7B0  # orientation|keyboardHidden|keyboard|screenSize|screenLayout|uiMode
    data = build(
        pkg, code, ver, label,
        activities=[
            (pkg + '.MainActivity', True, True, CONFIG),
            (pkg + '.GameActivity', False, True, CONFIG),
        ],
        permissions=['android.permission.INTERNET'],
    )
    open(out, 'wb').write(data)
    print('AndroidManifest.xml:', len(data), 'bytes, pkg', pkg)
