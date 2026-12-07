# OpenSWD3e 源码补丁（a3ohos_probe）

这些补丁只作用于 **本目录下的源码副本** `work/OpenSWD3e`，不改构建机上的原仓库。
全部为 `git diff` 生成，可用 `git apply` 重放。

| 补丁 | 文件 | 原因 | 是否平台相关 |
|---|---|---|---|
| `01_clang15_structured_binding.patch` | `src/platform/host_settings.cpp` | clang 15 不支持 lambda 捕获结构化绑定（C++20 P1091 是 clang 16） | 编译器版本，任何 clang 15 都会踩 |
| `02_clang15_no_incomplete_ranges.patch` | `src/role/player_control.cpp` | libc++ 15 默认关闭 `std::ranges` 算法（只需一处 `find`） | 同上 |
| `03_ohos_program_directory.patch` | `src/platform/log_file.cpp` | OHOS 上 `SDL_GetBasePath()` 返回 `assets://`；改用应用沙箱 filesDir | 鸿蒙专用，`#if __OHOS__` |
| `04_ohos_default_data_dir.patch` | `src/app/main.cpp` | 没有 `swd3r.toml` 时默认数据目录指向 `filesDir/game/MAINDIR/swd3e`，并默认跳过缺资源的启动器 | 鸿蒙专用，`#if __OHOS__` |
| `05_ohos_host_bridge.patch` | `src/platform/host_hooks.{h,cpp}`（新增）、`src/platform/audio_device.{h,cpp}`、`src/game/game.{h,cpp}`、`src/app/main.cpp` | 鸿蒙外壳（ArkTS）↔ 游戏的桥：`A3OHOS_ReopenAudio` / `A3OHOS_PauseAudio` 两个导出符号，让 `libxyjvkey.so` 能在切后台回来时重新打开 SDL 音频输出（OHAudio 流失效）；用原子指针挂 Game，不引入其它全局 | 鸿蒙专用；其它平台只是多编一个空转的桥，行为不变 |

## 从干净 clone 重放

```sh
cd work/OpenSWD3e
for p in ../../patches/0*.patch; do git apply "$p"; done
```

## 注意

- `work/OpenSWD3e` 是从构建机 `user@172.16.105.2:/home/user/a3/open` 取回的副本；
  它在本机的 `.git` 与远端同源（HEAD `9bc2b0e`）。
- 补丁 03/04 用 `#if defined(__OHOS__)` 包住，Linux/Windows 构建不受影响。
- 补丁 03 依赖链接 `ability_runtime`（`ohos_build/CMakeLists.txt` 和 `ohos_app/CMakeLists.txt` 都已加）。
- `shims/include/source_location` 不属于补丁：它是 include 路径层面的补丁，见 `toolchain.md` 坑 1。
