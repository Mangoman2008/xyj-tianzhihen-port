#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# 一条命令出 debug APK：
#   android/build.sh
#
# 不需要 Android SDK / aapt2 / gradle / zipalign —— 这台机器（鸿蒙 PC / openEuler
# aarch64）跑不了官方 x86_64 工具。做法：
#   · native：HarmonyOS SDK 的 aarch64 clang + NDK 的 sysroot/libc++（只读，不执行 NDK 的 clang）
#   · manifest：python3 scripts/mkmanifest.py 生成二进制 AXML（不用 aapt2）
#   · dex：build-tools 里的 d8.jar（纯 Java）
#   · 签名：apksigner.jar（纯 Java）
#   · 打包：python3 zipfile
#
# 可用环境变量覆盖：
#   ANDROID_JAR          编译期 android.jar（默认 ~/.cache/android-build/platform-36/android-36/android.jar）
#   BUILD_TOOLS          含 lib/d8.jar、lib/apksigner.jar 的目录（默认 .openhc-fix/tools/bt/android-14）
#   XYJ_ANDROID_NDK      NDK（只用 sysroot；默认 ~/.cache/android-build/android-ndk-r27）
#   XYJ_ANDROID_CLANG_DIR 本机可执行的 clang 目录（默认鸿蒙 SDK native/llvm/bin）
#   XYJ_ANDROID_CLANG_RES clang resource dir（默认 ~/.cache/android-build/clang15-res）
#   XYJ_FFMPEG_ROOT      Android FFmpeg 安装前缀（默认 ~/.cache/android-build/install-android）
#   JOBS                 并行度（默认 4）
# ---------------------------------------------------------------------------
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ANDROID_DIR="$ROOT/android"
BUILD="$ANDROID_DIR/build"
DIST="$ROOT/dist/android"
JOBS="${JOBS:-4}"

ANDROID_JAR="${ANDROID_JAR:-$HOME/.cache/android-build/platform-36/android-36/android.jar}"
if [ -z "${BUILD_TOOLS:-}" ]; then
    for candidate in \
        "$HOME/.cache/android-build/bt36/android-16" \
        "$HOME/WorkBuddy/.openhc-fix/tools/bt/android-14"; do
        if [ -f "$candidate/lib/d8.jar" ] && [ -f "$candidate/lib/apksigner.jar" ]; then
            BUILD_TOOLS="$candidate"
            break
        fi
    done
fi
BUILD_TOOLS="${BUILD_TOOLS:-}"
export XYJ_ANDROID_NDK="${XYJ_ANDROID_NDK:-$HOME/.cache/android-build/android-ndk-r27}"
export XYJ_ANDROID_CLANG_DIR="${XYJ_ANDROID_CLANG_DIR:-$HOME/.harmonybrew/Cellar/ohos-sdk/26.0.0.18_3/native/llvm/bin}"
export XYJ_ANDROID_CLANG_RES="${XYJ_ANDROID_CLANG_RES:-$HOME/.cache/android-build/clang15-res}"
export XYJ_FFMPEG_ROOT="${XYJ_FFMPEG_ROOT:-$HOME/.cache/android-build/install-android}"

PKG=com.xyj.tianzhihen
APP_NAME="天之痕"
VERSION_NAME="1.0.2"
VERSION_CODE=4
APK_NAME="xyj-tianzhihen-${VERSION_NAME}-android-arm64.apk"

say() { printf '\n\033[1;33m==> %s\033[0m\n' "$*"; }
die() { printf '\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }

say "检查工具"
command -v java >/dev/null || die "没有 java"
command -v javac >/dev/null || die "没有 javac"
command -v cmake >/dev/null || die "没有 cmake"
command -v ninja >/dev/null || die "没有 ninja"
command -v python3 >/dev/null || die "没有 python3"
[ -f "$ANDROID_JAR" ] || die "android.jar 不存在：$ANDROID_JAR"
[ -f "$BUILD_TOOLS/lib/d8.jar" ] || die "d8.jar 不存在：$BUILD_TOOLS/lib/d8.jar"
[ -f "$BUILD_TOOLS/lib/apksigner.jar" ] || die "apksigner.jar 不存在：$BUILD_TOOLS/lib/apksigner.jar"
[ -f "$XYJ_FFMPEG_ROOT/include/libavcodec/avcodec.h" ] || die "FFmpeg 头不存在：$XYJ_FFMPEG_ROOT/include"
[ -d "$XYJ_ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot" ] || die "NDK sysroot 不存在：$XYJ_ANDROID_NDK"
[ -x "$XYJ_ANDROID_CLANG_DIR/clang" ] || die "clang 不存在：$XYJ_ANDROID_CLANG_DIR/clang"
echo "android.jar   = $ANDROID_JAR"
echo "build-tools   = $BUILD_TOOLS"
echo "NDK sysroot   = $XYJ_ANDROID_NDK"
echo "clang         = $XYJ_ANDROID_CLANG_DIR"
echo "FFmpeg        = $XYJ_FFMPEG_ROOT"

# ---------------------------------------------------------------------------
say "编译 libSDL3.so / libmain.so（arm64-v8a）"
if [ ! -f "$BUILD/build.ninja" ]; then
    cmake -S "$ANDROID_DIR" -B "$BUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_DIR/toolchain/android-aarch64.cmake" \
        -DCMAKE_BUILD_TYPE=Release
fi
ninja -C "$BUILD" -j"$JOBS" main

[ -f "$BUILD/libmain.so" ] || die "libmain.so 没编出来"
[ -f "$BUILD/libSDL3.so" ] || die "libSDL3.so 没编出来"
"$XYJ_ANDROID_CLANG_DIR/llvm-strip" --strip-unneeded "$BUILD/libmain.so" "$BUILD/libSDL3.so" || true

# ---------------------------------------------------------------------------
say "编译 Java + d8"
rm -rf "$BUILD/classes" "$BUILD/dex" "$BUILD/apk"
mkdir -p "$BUILD/classes" "$BUILD/dex" "$BUILD/apk/lib/arm64-v8a" "$BUILD/apk/assets"

SDL_JAVA="$ROOT/thirdparty/SDL/android-project/app/src/main/java"
mapfile -t JAVA_SOURCES < <(find "$ANDROID_DIR/app/src" "$SDL_JAVA" -name '*.java' -type f)
javac -source 8 -target 8 -Xlint:-options -encoding UTF-8 \
    -bootclasspath "$ANDROID_JAR" -d "$BUILD/classes" \
    "${JAVA_SOURCES[@]}"

java -cp "$BUILD_TOOLS/lib/d8.jar" com.android.tools.r8.D8 \
    --lib "$ANDROID_JAR" --min-api 28 --output "$BUILD/dex" \
    $(find "$BUILD/classes" -name '*.class' -type f)

[ -f "$BUILD/dex/classes.dex" ] || die "d8 没有产出 classes.dex"

# ---------------------------------------------------------------------------
say "生成 AndroidManifest.xml（无 aapt）"
python3 "$ANDROID_DIR/scripts/mkmanifest.py" \
    "$BUILD/apk/AndroidManifest.xml" "$PKG" "$APP_NAME" "$VERSION_CODE" "$VERSION_NAME"

# ---------------------------------------------------------------------------
say "收集 native 库"
cp -f "$BUILD/libmain.so" "$BUILD/libSDL3.so" "$BUILD/apk/lib/arm64-v8a/"
cp -f "$XYJ_ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" \
      "$BUILD/apk/lib/arm64-v8a/"

# FFmpeg 6.1.1 的 SONAME 是不带版本号的 libavformat.so 等，APK 里就按这个名字放。
for pair in \
    "libavformat.so.60:libavformat.so" \
    "libavcodec.so.60:libavcodec.so" \
    "libavutil.so.58:libavutil.so" \
    "libswscale.so.7:libswscale.so" \
    "libswresample.so.4:libswresample.so"; do
    src="${pair%%:*}"; dst="${pair##*:}"
    [ -f "$XYJ_FFMPEG_ROOT/lib/$src" ] || die "缺 $XYJ_FFMPEG_ROOT/lib/$src"
    cp -Lf "$XYJ_FFMPEG_ROOT/lib/$src" "$BUILD/apk/lib/arm64-v8a/$dst"
done

# ---------------------------------------------------------------------------
say "放 assets（启动器页 + font.bin + launcher 图）"
cp -r "$ANDROID_DIR/app/assets/." "$BUILD/apk/assets/"

say "放资源（图标 + 最小 resources.arsc）"
cp -r "$ANDROID_DIR/app/res" "$BUILD/apk/res"
cp -f "$ANDROID_DIR/app/resources.arsc" "$BUILD/apk/resources.arsc"

cp -f "$BUILD/dex/classes.dex" "$BUILD/apk/classes.dex"

# ---------------------------------------------------------------------------
say "打包（python zipfile，不用 zipalign）"
python3 - "$BUILD/apk" "$BUILD/unsigned.apk" <<'PY'
import os, sys, zipfile
root, out = sys.argv[1], sys.argv[2]
if os.path.exists(out):
    os.remove(out)
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    for base, dirs, files in os.walk(root):
        dirs.sort(); files.sort()
        for name in files:
            full = os.path.join(base, name)
            rel = os.path.relpath(full, root).replace(os.sep, '/')
            if rel == 'resources.arsc':
                # resources.arsc 必须 STORED 且 data 4 字节对齐（Android 11+ 会 mmap）。
                need = (-(z.fp.tell() + 30 + len(rel))) % 4
                if need:
                    # 30 + len(dummy) 的 local header 长度要 ≡ need（mod 4）
                    dummy = {1: 'pad', 2: 'padx', 3: 'p'}[need]
                    z.writestr(zipfile.ZipInfo(dummy), b'', compress_type=zipfile.ZIP_STORED)
                zi = zipfile.ZipInfo(rel)
                zi.compress_type = zipfile.ZIP_STORED
                with open(full, 'rb') as f:
                    z.writestr(zi, f.read())
            else:
                z.write(full, rel)
print('entries:', len(zipfile.ZipFile(out).namelist()))
PY

# ---------------------------------------------------------------------------
say "签名（debug keystore，首次运行自动生成）"
KEYSTORE="$ANDROID_DIR/debug.keystore"
if [ ! -f "$KEYSTORE" ]; then
    keytool -genkeypair -keystore "$KEYSTORE" -storepass android -keypass android \
        -alias androiddebugkey -dname "CN=Android Debug,O=Android,C=US" \
        -keyalg RSA -keysize 2048 -validity 10000 >/dev/null 2>&1
    echo "generated $KEYSTORE"
fi

mkdir -p "$DIST"
rm -f "$DIST/$APK_NAME"
java -jar "$BUILD_TOOLS/lib/apksigner.jar" sign \
    --ks "$KEYSTORE" --ks-pass pass:android --key-pass pass:android \
    --ks-key-alias androiddebugkey --min-sdk-version 28 \
    --v2-signing-enabled true --v3-signing-enabled true --v4-signing-enabled false \
    --out "$DIST/$APK_NAME" "$BUILD/unsigned.apk"
rm -f "$DIST/$APK_NAME.idsig"

# ---------------------------------------------------------------------------
say "自检"
python3 - "$DIST/$APK_NAME" "$PKG" <<'PY'
import sys, zipfile
path, pkg = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(path)
names = z.namelist()
need = ['AndroidManifest.xml', 'classes.dex', 'resources.arsc',
        'res/mipmap-hdpi/ic_launcher.png', 'res/mipmap-xxxhdpi/ic_launcher.png',
        'lib/arm64-v8a/libmain.so', 'lib/arm64-v8a/libSDL3.so',
        'lib/arm64-v8a/libc++_shared.so',
        'lib/arm64-v8a/libavcodec.so', 'lib/arm64-v8a/libavformat.so',
        'assets/launcher/index.html', 'assets/asset/font.bin']
missing = [n for n in need if n not in names]
if missing:
    print('MISSING:', missing); sys.exit(1)
mani = z.read('AndroidManifest.xml')
if pkg.encode('utf-16-le') not in mani:
    print('manifest 里找不到包名'); sys.exit(1)
dex = z.read('classes.dex')
if dex[:4] != b'dex\n':
    print('classes.dex magic 不对'); sys.exit(1)
arsc = z.read('resources.arsc')
if arsc[:2] != b'\x02\x00':
    print('resources.arsc magic 不对'); sys.exit(1)
zi = z.getinfo('resources.arsc')
if zi.compress_type != zipfile.ZIP_STORED:
    print('resources.arsc 必须 STORED'); sys.exit(1)
data_off = zi.header_offset + 30 + len(zi.filename.encode('utf-8')) + len(zi.extra)
if data_off % 4 != 0:
    print('resources.arsc 未 4 字节对齐:', data_off); sys.exit(1)
for n in names:
    if n.startswith('lib/') and n.endswith('.so'):
        if z.read(n)[:4] != b'\x7fELF':
            print('不是 ELF:', n); sys.exit(1)
print('OK  entries=%d  manifest=%d B  dex=%d B' % (len(names), len(mani), len(dex)))
PY

ls -lh "$DIST/$APK_NAME"
say "完成：$DIST/$APK_NAME"
echo "安装（手机开 USB 调试后）： adb install -r \"$DIST/$APK_NAME\""
