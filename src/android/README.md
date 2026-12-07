# 天之痕 Android 版（启动器 → 开始游戏）

把 OpenSWD3e（A3，C++20 + SDL3 + FFmpeg）交叉编译成 `arm64-v8a` 的 Android APK。
外层是一个全屏 WebView 启动器（暗底金字，复用 `dist/android-launcher/index.html` 的布局），
点「开始游戏」进入 `SDLActivity`；游戏数据不进 APK，首启由启动器页下载 1.4 GB 再解压。

产物：`../dist/android/xyj-tianzhihen-1.0.2-android-arm64.apk`
（13,257,039 B；SHA-256 `a3a9d0d1971d1c49192294048fb1b87bc516c35c59c56b86291175b5c66bb347`；
versionCode 4，debug 自签名，APK Signature Scheme v3；带「天」徽记图标）

---

## 1. 现状

| 项 | 状态 |
|---|---|
| 原生 `libmain.so` / `libSDL3.so` | ✅ 已编出（aarch64 Android，API 28） |
| APK 打包 + 签名 | ✅ `apksigner verify` 通过（v2 + v3） |
| AndroidManifest（无 aapt2，Python 生成 AXML） | ✅ androguard 可完整解析，包名/两个 Activity/横屏/cleartext 正确 |
| 依赖符号 | ✅ `libmain.so` 只有 `_Unwind_Resume`（bionic libc 提供）和弱符号 `memfd_create` 未在本 APK 内定义；其余 SDL/FFmpeg/libc++ 符号都能从随包 .so 解析 |
| 启动器页 / 下载 / 解压 / 删除 / 日志按钮 | ✅ 真机验证 |
| 手机屏幕手柄（方向/确定/取消/跑/退出） | ✅ 真机验证，JNI 注入 SDL 事件队列 |
| 真机安装 / 进游戏 / 声音 | ✅ PLU-AL10（HarmonyOS 4.x，2832x1316，density 560，API 36） |
| 横屏 138 px 黑带 | ✅ 修好：`FLAG_LAYOUT_NO_LIMITS` + 全树 `fitsSystemWindows=false` + surface MATCH_PARENT；真机 `surface=2832x1316 @0,0`、`insets=0` |
| 输入法把画面顶下去 | ✅ 修好：系统 IME 完全不弹（SDLSurface 输入连接返回 null + C++ 不调 `SDL_StartTextInput`），改用内置键盘 |
| 修改器（金钱/角色/剧情） | ✅ 面板/命令已加；待真机截图复验 |
| 图标 / 桌面名 | ✅ 手写最小 `resources.arsc`（`mipmap/ic_launcher`，72/192px）+ manifest `icon/roundIcon/label=天之痕`；apktool 解出，待安装复验 |
| 走地图 / 对话 / 战斗 | ✅ 玩家操作确认可玩（内置键盘/手柄） |

> 真机只验证了一台 PLU-AL10；其它 ROM 的 full-bleed/inset 行为可能不同，但都有 `FLAG_LAYOUT_NO_LIMITS` + legacy 兜底。

---

## 2. 为什么构建方式这么怪

本机是 **鸿蒙 PC（aarch64）**，目标构建机（`172.16.105.2` 的 openEuler VM）也是 **aarch64**。
官方 Android SDK / NDK 的 `aapt2`、`zipalign`、NDK 里的 `clang` 全是 **x86_64 ELF**，
在 aarch64 上直接 `Exec format error`；qemu-user 也没有 x86_64 binfmt。所以：

| 步骤 | 做法 |
|---|---|
| C/C++ 编译 | 用 **本机能跑的 aarch64 clang**（鸿蒙 SDK 的 clang 15）+ `--target=aarch64-linux-android28` + **NDK 的 sysroot/libc++/bionic 头文件**。只读 NDK 的数据，不执行 NDK 的二进制 |
| SDL3 | 不用 SDL 自己的 CMake（它要 Android 平台模式），按 `thirdparty/SDL/Android.mk` 的源文件清单手工编成 `libSDL3.so` |
| AndroidManifest | `scripts/mkmanifest.py` 手写二进制 AXML（无 resources.arsc、无图标） |
| classes.dex | build-tools 里的 `lib/d8.jar`（纯 Java，JDK 25 能跑） |
| 签名 | `lib/apksigner.jar`（纯 Java） |
| 打包 | `python3 zipfile`（不 zipalign；.so 压缩存放，安装时解压） |

**不需要** Android SDK 的 `sdkmanager` / gradle / aapt2 / adb。

---

## 3. 构建环境

本机实际用的路径（脚本会自动探测，均可用环境变量覆盖）：

| 组件 | 默认路径 / 环境变量 | 说明 |
|---|---|---|
| JDK | `java` / `javac`（OpenJDK 25） | |
| CMake / Ninja / Python3 | PATH | CMake ≥ 3.20 |
| `android.jar` | `ANDROID_JAR` = `~/.cache/android-build/platform-36/android-36/android.jar` | 只是编译期 classpath；来自 `platform-36_r02.zip` |
| d8 / apksigner | `BUILD_TOOLS` = `~/.cache/android-build/bt36/android-16` | 只用里面的 `lib/d8.jar`、`lib/apksigner.jar`；来自 `build-tools_r36_linux.zip` |
| NDK | `XYJ_ANDROID_NDK` = `~/.cache/android-build/android-ndk-r27` | **只用** `toolchains/llvm/prebuilt/linux-x86_64/sysroot` |
| clang | `XYJ_ANDROID_CLANG_DIR` = `~/.harmonybrew/Cellar/ohos-sdk/26.0.0.18_3/native/llvm/bin` | 必须是本机可执行的 aarch64 clang |
| clang resource | `XYJ_ANDROID_CLANG_RES` = `~/.cache/android-build/clang15-res` | clang 15 的 builtin 头 + NDK 的 `libclang_rt.builtins-aarch64-android.a` |
| FFmpeg | `XYJ_FFMPEG_ROOT` = `~/.cache/android-build/install-android` | FFmpeg 6.1.1 for Android arm64（含 `include/`、`lib/`） |

缺失的数据可以这样补（只下载、不执行 x86 程序）：

```sh
mkdir -p ~/.cache/android-build
cd ~/.cache/android-build

# android.jar（API 36；只是 jar）
curl -L -o platform-36.zip https://dl.google.com/android/repository/platform-36_r02.zip
unzip -q platform-36.zip -d platform-36

# d8.jar / apksigner.jar（其余 x86 工具不用）
curl -L -o build-tools_r36.zip https://dl.google.com/android/repository/build-tools_r36_linux.zip
unzip -q build-tools_r36.zip -d bt36

# NDK（只用 sysroot；约 660 MB）
curl -L -o android-ndk-r27.zip https://dl.google.com/android/repository/android-ndk-r27-linux.zip
unzip -q android-ndk-r27.zip
```

`clang15-res` 的来历：把鸿蒙 clang 15 的 resource include 拷出来，再把 NDK 里的
`libclang_rt.builtins-aarch64-android.a` 放进它的 `lib/linux/`。没有它，C++ 链接会缺
`__divti3` 一类的 builtin。文件不大（11 MB），当前机器上已经就绪。

FFmpeg 预编译（`install-android`）是之前 ffmpeg 6.1.1 交叉编译的产物，
配置见 `~/.cache/android-build/cfg-ffmpeg3.log`。它的 SONAME 是**不带版本号**的
`libavformat.so` / `libavcodec.so` / `libavutil.so` / `libswscale.so` / `libswresample.so`，
所以 APK 里也按这些名字放，不要改成 `.so.60`。

---

## 4. 构建

```sh
cd /storage/Users/currentUser/WorkBuddy/xyj_all
./android/build.sh
```

脚本会：cmake+ninja 编 `libSDL3.so`/`libmain.so` → javac + d8 → 生成 AXML → 收集
`.so`/assets/图标 → zip → apksigner → 自检（manifest / dex / ELF / 资源 / 必需条目）。

图标：`scripts/mkresources.py` 用 PIL 把 `tools/qa/shots/icon_256.png` 缩成
`res/mipmap-hdpi/ic_launcher.png`（72）和 `res/mipmap-xxxhdpi/ic_launcher.png`（192），
并手写 728 B 的 `resources.arsc`（只有 `mipmap/ic_launcher` 一条，id `0x7f010000`）。
`build.sh` 把 `resources.arsc` 以 **STORED + 4 字节对齐**（Android 11+ 要 mmap）放进 APK；
manifest 用 `android:icon/roundIcon=@mipmap/ic_launcher`、`android:label=天之痕`。
没有 aapt2，所以没有 adaptive icon（anydpi-v26）；`apktool d` 能正常解出图标/资源表。

产物：`dist/android/xyj-tianzhihen-1.0.2-android-arm64.apk`

常用覆盖：

```sh
JOBS=8 ./android/build.sh
ANDROID_JAR=/path/android.jar BUILD_TOOLS=/path/bt XYJ_FFMPEG_ROOT=/path/ffmpeg ./android/build.sh
```

---

## 5. 安装

```sh
adb install -r dist/android/xyj-tianzhihen-1.0.2-android-arm64.apk
```

没有 adb 就把 APK 拷到手机（微信/网盘/U 盘都行），在文件管理器里点开安装；
需要允许「安装未知来源应用」。系统要求 **Android 9（API 28）及以上、arm64**。

> 签名是 debug keystore（`android/debug.keystore`，密码 `android`），
> 升级安装时只要还是这个 keystore 就能覆盖。

---

## 6. 首次运行与数据

1. 打开 App → 全屏启动器页，显示「还没有游戏资源」。
2. 点「下载资源」（约 1.4 GB；先走 `gh-proxy.com`，失败自动换 GitHub 直连），
   再等「解压中」结束（解压后约 1.7 GB）。**峰值占用约 3.2 GB**（zip 还在时），
   成功后 zip 自动删除。
3. 显示「游戏资源已就绪」后点「开始游戏」。

数据来源：`https://github.com/kunruiw1991/tianzhihen-online/releases/download/tianzhihen-203/TianZhiHen-2.03-HDD.zip`
（1,497,605,851 字节；zip 内是 `MAINDIR/swd3e/` + `MAINDIR/video/`）。

落地布局（`ProgramDirectory()` 在 Android 上返回 `Context.getFilesDir()`）：

```
/data/user/0/com.xyj.tianzhihen/files/
├── asset/font.bin              ← 从 APK assets 拷出（2.85 MB，A3 必需）
├── asset/launcher/*            ← 原版启动器图（14 个）
├── game/MAINDIR/swd3e/         ← MAPS.dat、*.dat、Music/…
├── game/MAINDIR/video/         ← *.bik / *.Ani（swd3e 的兄弟目录）
└── logs/swd3er-*.log           ← 引擎日志（启动器「日志」按钮可看）
```

下载/解压/删除都在 `ResourceManager.java`；解压后会自动找 `MAPS.dat` 并归位到上面的路径。
「删除资源」会删掉 `files/game` 和 zip。

---

## 7. 横屏 / 全屏（真机修好的最终方案）

真机（PLU-AL10 / HarmonyOS 4）上第一版横屏顶部有 138~276 px 黑带。诊断数据表明：
`decor/content` 都是 2832x1316，但 **SurfaceView 被放在 y=138**（`surface=2832x1316 @0,138`），
不是 surface 尺寸不对。根因是 HarmonyOS 兼容层把窗口/内容按状态栏 inset 下移，`FLAG_FULLSCREEN`
只隐藏了图标、没移动窗口。

最终 `GameActivity` 里做了四件事（缺一不可，均在 API 28 可用）：
1. `getWindow().addFlags(FLAG_LAYOUT_NO_LIMITS | FLAG_LAYOUT_IN_SCREEN)`（onCreate + onResume）；
2. 递归 `setFitsSystemWindows(false)` + `setClipToPadding(false)` 全树；
3. 找到 SDLSurface：`LayoutParams=MATCH_PARENT`、`translationX/Y=0`、`setY(0)`、`setPadding(0)`，
   父容器 padding 清零；
4. 兜底：API 30+ `setDecorFitsSystemWindows(false)`（try/catch）。

真机结果：
```
decor=2832x1316 @0,0  content=2832x1316
surface=2832x1316 @0,0 top=0 y=0
insets t=0 b=0 l=0 r=0
letterbox=(538,0,2293,1316)   # 4:3，左右黑边，画面按比例满高
```
> 教训：`android:theme` 资源引用、`WindowInsetsController`、`wide_map` 强制这几项在未验证前不要一起上；
> 这台机器上真正管用的是 `FLAG_LAYOUT_NO_LIMITS` 系列。

## 7.1 输入法（不弹系统 IME）

系统 IME 会把窗口顶下去（`adjustNothing` 在这台兼容层上无效）。最终：
- `GameActivity.createSDLSurface()` 返回的 `SDLSurface` 重写 `onCreateInputConnection()` → **null**；
- C++ `game.cpp` 在 `__ANDROID__` 下**不调用 `SDL_StartTextInput`**（只这一处分支；`SDL_EVENT_TEXT_INPUT` 仍由 JNI 注入，`Game::TypeText` 原样处理）；
- 内置键盘 `SoftKeyboard`：A-Z 0-9 + 退格/清除/确定/取消/收起；左下「⌨ 输入」或右上「⌨」打开；
- 字符 → `nativeSendText` → `SDL_PushEvent(SDL_EVENT_TEXT_INPUT)`；退格/确定/取消 → Backspace/Return/Escape 键事件。

## 7.2 修改器

`TrainerPanel`（右上「改」）只做一件事：把命令写到 `getFilesDir()/.cheat_cmd`。
引擎 `Game::ApplyTrainer` 每 250 ms 轮询、逐行执行并删除该文件（Android 的 `ProgramDirectory()` 就是 `getFilesDir()`）。

| 面板 | 写出的命令 |
|---|---|
| 金钱 1万/10万/99万 | `gold 10000` / `100000` / `999999`（设为绝对值） |
| 满血 / 经验10万 | `heal` / `exp 100000` |
| 等级 30/50/99 | `level 30` / `50` / `99` |
| 属性 200/500/999 | `stat 200` / `500` / `999` |
| 输入目标 等级/属性 | 数字键盘 + 「应用」→ `level N` / `stat N` |
| 输入目标 事件 | 数字键盘 + 「跳转」两次确认 → `event N` |
| 输入目标 旗标 | 数字键盘 + 「旗标开/关」→ `flag N 1` / `flag N 0` |

也可以自己写 `files/.cheat_cmd`（一行一条，引擎下一次轮询拿走）：
```
gold 999999
heal
exp 100000
level 30
stat 200
flag 1234 1
event 4018
```
`event` 在剧情事件正在跑时会被拒绝（日志 `trainer: event N not run`）；`level` 1..99、`flag` 0..8191、`event` 1..65535。

## 8. 操作

游戏内左下是方向盘，右下三个圆钮：

| 按钮 | 键 | 用途 |
|---|---|---|
| 方向盘 | 方向键 | 走地图 / 菜单光标 |
| 确定 | Enter | 对话、确认、战斗指令 |
| 取消 | Esc | 取消 / 打开菜单 |
| 跑 | Shift | 按住跑（原版 shift） |
| 键（右上） | — | 隐藏/显示整套按键（过场时用） |
| ⌨（右上）/「⌨ 输入」（左下） | — | 打开内置键盘（A-Z 0-9 + 退格/清除/确定/取消） |
| 改（右上） | — | 打开修改器面板（金钱/角色/剧情） |
| 退出（右上） | — | 回启动器 |

屏幕上**按钮以外**的区域会把触摸透传给 SDL（SDL3 默认把触摸合成鼠标事件），
所以原版那种鼠标点的对话框/启动器也能点。Android 返回键 = Esc。

---

## 9. 相对鸿蒙版改了什么（只动 Android 分支，不影响 `XYJ_A3=ON` 的鸿蒙构建）

源码在 `tools/data/stats/a3ohos_probe/work/OpenSWD3e`：

1. `src/platform/log_file.cpp`：`ProgramDirectory()` 增加 `__ANDROID__` 分支，
   用 `SDL_GetAndroidInternalStoragePath()`（即 `getFilesDir()`）。
2. `src/platform/file_system.cpp`：`AssetDirectory()` 的 OHOS 分支扩成
   `__OHOS__ || __ANDROID__`，资源从 `files/asset/` 读。
3. `src/app/main.cpp`：`__OHOS__` 的数据目录自动探测 + 屏幕键盘 hint 扩到 Android。
4. `src/game/game.cpp`：`smooth_motion` 默认关、`render_scale` 上限 2 的 OHOS 适配扩到 Android；
   `__ANDROID__` 下不调用 `SDL_StartTextInput`（系统 IME 会顶窗口，文字由内置键盘注入）。
5. `android/shims/include/source_location`：本工程自己的 `<source_location>` 兜底，guard 含
   `__cplusplus >= 202002L`（NDK r27 的 libc++ 已自带该头，但 clang 15 的 `_LIBCPP_STD_VER` 可能未定义）。
   原来的 `a3ohos_probe/shims` 保持不动，鸿蒙构建不受影响。

补丁文件：`android/patches/0001-android-platform.patch`。

新增（全部在 `android/`）：
`CMakeLists.txt`、`toolchain/android-aarch64.cmake`、`jni/android_input.cpp`、
`app/src/com/xyj/tianzhihen/{MainActivity,GameActivity,ResourceManager,ControlPad,SoftKeyboard,Trainer,TrainerPanel}.java`、
`app/assets/launcher/index.html`、`app/res/mipmap-*`、`app/resources.arsc`、
`scripts/mkmanifest.py`、`scripts/dump_axml.py`、`scripts/mkresources.py`、`scripts/dump_arsc.py`、`build.sh`。

---

## 10. 已知限制（按重要性）

1. **Bink 过场影片暂不支持**：当前 Android FFmpeg 是 `--disable-everything` 的最小配置，
   没编 `bink` 解码器。`MAINDIR/video/*.bik`（OP.bik 等 12 个）会打开失败并被引擎跳过，
   `.Ani` 剧情动画（MAni，自带解码器）不受影响。补法见附录，编一个带
   `--enable-decoder=bink,binkaudio_rdft,binkaudio_dct --enable-demuxer=bink` 的 FFmpeg 即可。
2. **FFmpeg 预编译 .so 是 4 KB 页对齐**：Android 15 的 16 KB 页设备可能装不上或加载失败。
   重编 FFmpeg 时加 `--extra-ldflags=-Wl,-z,max-page-size=16384` 可解。
3. **只打 arm64-v8a**：没有 armeabi-v7a / x86_64。
4. **A3 自带启动器会再出现一次**（原版「開始遊戲」画面，鼠标/触摸可点）。
   想直接进标题，可在首次运行后于 `files/swd3r.toml` 写 `[game] launcher = false`。
5. **名字输入**用内置键盘（A-Z 0-9）；中文名需要系统 IME，但那会把窗口顶下去，故不启用。
6. **修改器的 gold/exp 是“设为绝对值”**，不是加；event 在剧情进行中会被拒绝。
7. **存档兼容性**：PC 原版存档疑似与 A3 重写版不兼容（见交接文档）；游戏内新建存档可用。
8. **资源下载没有断点续传**：失败会删 `.part` 从头再来；1.4 GB。下载+解压峰值约 3.2 GB 空间。
9. 图标是手写的最小 `resources.arsc`（只有 `mipmap/ic_launcher` 一条、hdpi/xxxhdpi 两个 PNG）；
   没有 adaptive icon（API 26+ 的 anydpi-v26），桌面显示传统方形图标。
10. **full-bleed 是设备相关**：`FLAG_LAYOUT_NO_LIMITS` 在其它 ROM 上可能造成窗口过大/过小；
    真机基线是 PLU-AL10 / HarmonyOS 4.x（2832x1316 / density 560 / API 36）。

---

## 11. 排错

- 启动器页「日志」：读 `files/logs/` 最新 `swd3er-*.log` 的最后 12 KB（1.0.1 起不再写 android-ui.log）。
- `adb logcat -s XYJ/MAIN XYJ/RES XYJ/PAD XYJ/INPUT SDL`：
  - `XYJ/RES` 下载/解压进度、错误；
  - `XYJ/INPUT` 每次虚拟按键 scancode / 是否 push 成功；
  - SDL 的 `Running main function SDL_main from library .../libmain.so` 说明原生入口被调到了。
- 卡在「开始游戏」黑屏：先看 `libmain.so` 是否被 `dlopen`；看日志里有没有
  `settings:`/`video:`/`assets ... font=1` 行。
- 修改器没反应：确认命令写到了 `files/.cheat_cmd`；引擎日志有 `trainer: ...` 行；
  剧情进行中 `event` 会被拒绝。
- 下载失败：确认手机能访问 GitHub；启动器会打印 HTTP 码/异常。

---

## 附录：把 Bink 过场编进 FFmpeg（可选）

在 ffmpeg 6.1.1 源码目录，把原来 `cfg-ffmpeg3.log` 里的 configure 命令的
`--enable-decoder` / `--enable-demuxer` 加上：

```
--enable-decoder='h264,hevc,aac,mp3,flac,opus,vorbis,vp8,vp9,av1,pcm_s16le,mjpeg,bink,binkaudio_rdft,binkaudio_dct'
--enable-demuxer='mov,matroska,hls,dash,mpegts,flv,aac,mp3,wav,ogg,bink'
--extra-ldflags='-Wl,-z,max-page-size=16384'
```

`--prefix` 指到新的目录，`make -j4 && make install`，然后：

```sh
XYJ_FFMPEG_ROOT=/new/prefix ./android/build.sh
```

注意 APK 里的文件名仍要用无版本号的 `libavformat.so` 等（脚本会按固定名字拷）。
