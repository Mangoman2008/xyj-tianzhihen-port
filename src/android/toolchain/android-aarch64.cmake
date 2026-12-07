# ---------------------------------------------------------------------------
# aarch64 host -> aarch64 Android (arm64-v8a) 交叉工具链
#
# 为什么不用 NDK 的 build/cmake/android.toolchain.cmake：
#   官方 NDK 的 prebuilt/linux-x86_64/bin/clang 是 x86_64 ELF，在鸿蒙 PC
#   （aarch64）和 openEuler aarch64 VM 上都会 "Exec format error"。
#   本机/目标 VM 上能跑的 clang 是 HarmonyOS SDK 的 aarch64 版；它支持
#   --target=aarch64-linux-androidNN，配合 NDK 的 sysroot/libc++/bionic
#   头文件即可生成 Android 产物（ffmpeg 那次就是这么编的）。
#
# 这不是 CMake 的 Android 平台模式：CMAKE_SYSTEM_NAME 保持 Linux，避免
# CMake 去找 NDK 的 x86_64 工具；编译目标由 --target 决定。
# ---------------------------------------------------------------------------
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(XYJ_ANDROID_NDK "$ENV{XYJ_ANDROID_NDK}" CACHE PATH "Android NDK（只用其中的 sysroot，不执行它的二进制）")
set(XYJ_ANDROID_CLANG_DIR "$ENV{XYJ_ANDROID_CLANG_DIR}" CACHE PATH "能在本机运行的 clang 目录")
set(XYJ_ANDROID_CLANG_RES "$ENV{XYJ_ANDROID_CLANG_RES}" CACHE PATH "clang resource dir（Android builtins/unwind）")
set(XYJ_ANDROID_API "28" CACHE STRING "minSdk / target API level")

if(NOT XYJ_ANDROID_NDK)
    set(XYJ_ANDROID_NDK "$ENV{HOME}/.cache/android-build/android-ndk-r27")
endif()
if(NOT XYJ_ANDROID_CLANG_DIR)
    set(XYJ_ANDROID_CLANG_DIR "$ENV{HOME}/.harmonybrew/Cellar/ohos-sdk/26.0.0.18_3/native/llvm/bin")
endif()
if(NOT XYJ_ANDROID_CLANG_RES)
    set(XYJ_ANDROID_CLANG_RES "$ENV{HOME}/.cache/android-build/clang15-res")
endif()

set(XYJ_ANDROID_SYSROOT "${XYJ_ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64/sysroot")

if(NOT EXISTS "${XYJ_ANDROID_CLANG_DIR}/clang")
    message(FATAL_ERROR "找不到可在本机运行的 clang：${XYJ_ANDROID_CLANG_DIR}/clang
请设 XYJ_ANDROID_CLANG_DIR，例如鸿蒙 SDK 的 native/llvm/bin。")
endif()
if(NOT EXISTS "${XYJ_ANDROID_SYSROOT}/usr/include/android/api-level.h")
    message(FATAL_ERROR "找不到 NDK sysroot：${XYJ_ANDROID_SYSROOT}")
endif()

set(CMAKE_C_COMPILER   "${XYJ_ANDROID_CLANG_DIR}/clang")
set(CMAKE_CXX_COMPILER "${XYJ_ANDROID_CLANG_DIR}/clang++")
set(CMAKE_ASM_COMPILER "${XYJ_ANDROID_CLANG_DIR}/clang")
set(CMAKE_AR           "${XYJ_ANDROID_CLANG_DIR}/llvm-ar")
set(CMAKE_RANLIB       "${XYJ_ANDROID_CLANG_DIR}/llvm-ranlib")
set(CMAKE_STRIP        "${XYJ_ANDROID_CLANG_DIR}/llvm-strip")

set(_target "--target=aarch64-linux-android${XYJ_ANDROID_API}")
set(_sysroot "--sysroot=${XYJ_ANDROID_SYSROOT}")
if(EXISTS "${XYJ_ANDROID_CLANG_RES}")
    set(_resources "-resource-dir=${XYJ_ANDROID_CLANG_RES}")
else()
    set(_resources "")
endif()

set(CMAKE_C_FLAGS_INIT   "${_target} ${_sysroot} ${_resources} -fPIC -O2")
set(CMAKE_CXX_FLAGS_INIT "${_target} ${_sysroot} ${_resources} -fPIC -O2")
set(CMAKE_ASM_FLAGS_INIT "${_target} ${_sysroot} ${_resources}")

# 共享库链接：16 KB 页对齐（Android 15 要求），不用可执行文件那套 crt。
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_target} ${_sysroot} ${_resources} -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${CMAKE_SHARED_LINKER_FLAGS_INIT}")

# 编译器检查只编译不链接，避免 CMake 试图生成 Android 可执行文件。
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH "${XYJ_ANDROID_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
