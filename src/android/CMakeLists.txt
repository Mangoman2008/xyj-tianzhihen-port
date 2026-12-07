# ---------------------------------------------------------------------------
# 天之痕 Android 版：libSDL3.so + libmain.so
#
# 这里的 CMake 不依赖 Android NDK 的 host 二进制（官方 NDK 的 clang 是
# x86_64 ELF，在 aarch64 的鸿蒙 PC / openEuler VM 上跑不起来）。编译器用
# HarmonyOS SDK 自带的 aarch64 clang，只借 NDK 的 sysroot / libc++ / bionic
# 头文件和库 —— 和 ffmpeg 那套交叉编译（见 toolchain/android-aarch64.cmake）一致。
#
# 因为不是 CMake 的 Android 平台模式，SDL3 的 CMake 不能直接用，这里按
# thirdparty/SDL/Android.mk 的源文件清单手工把它们编成 libSDL3.so。
# ---------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)
project(xyj_android LANGUAGES C CXX)

set(XYJ_ROOT        ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(SDL_SRC         ${XYJ_ROOT}/thirdparty/SDL)
set(A3_SRC          ${XYJ_ROOT}/tools/data/stats/a3ohos_probe/work/OpenSWD3e)
set(A3_SHIMS        ${CMAKE_CURRENT_SOURCE_DIR}/shims/include)
set(FFMPEG_ROOT     "$ENV{XYJ_FFMPEG_ROOT}" CACHE PATH "Android FFmpeg 安装前缀（含 include/ 与 lib/）")
set(TOMLPP_DIR      ${A3_SRC}/third_party/src/tomlplusplus)

if(NOT EXISTS ${A3_SRC}/src/app/main.cpp)
    message(FATAL_ERROR "找不到 OpenSWD3e 源码：${A3_SRC}")
endif()
if(NOT FFMPEG_ROOT OR NOT EXISTS ${FFMPEG_ROOT}/include/libavcodec/avcodec.h)
    message(FATAL_ERROR
        "没有 Android FFmpeg：请设置 XYJ_FFMPEG_ROOT（含 include/libavcodec/avcodec.h）\n"
        "本机现成的在 ~/.cache/android-build/install-android；build.sh 会自动探测。")
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_SKIP_RPATH ON)

# ---------------------------------------------------------------------------
# SDL_BuildConfig：Android 分支的预置配置，代替 SDL 自己 configure_file 的那份。
# SDL_internal.h 里是 #include "SDL_build_config.h"（引号），所以把
# android/cmake/SDL3 放进 include 路径，让同目录的 shim 被找到。
# ---------------------------------------------------------------------------
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/cmake/SDL3)
include_directories(${SDL_SRC}/include ${SDL_SRC}/include/build_config ${SDL_SRC}/src)

# Android.mk 的清单（SDL 3.5.0）
set(SDL_GLOBS
    src/*.c
    src/atomic/*.c
    src/audio/*.c
    src/audio/android/*.c
    src/audio/dummy/*.c
    src/audio/aaudio/*.c
    src/audio/openslES/*.c
    src/camera/*.c
    src/camera/android/*.c
    src/camera/dummy/*.c
    src/core/*.c
    src/core/android/*.c
    src/cpuinfo/*.c
    src/dialog/SDL_dialog.c
    src/dialog/SDL_dialog_utils.c
    src/dialog/android/SDL_androiddialog.c
    src/dynapi/*.c
    src/events/*.c
    src/io/*.c
    src/io/generic/*.c
    src/gpu/*.c
    src/gpu/vulkan/*.c
    src/gpu/xr/*.c
    src/haptic/*.c
    src/haptic/android/*.c
    src/haptic/dummy/*.c
    src/haptic/hidapi/*.c
    src/hidapi/*.c
    src/hidapi/android/*.cpp
    src/joystick/*.c
    src/joystick/android/*.c
    src/joystick/dummy/*.c
    src/joystick/hidapi/*.c
    src/joystick/steam/*.c
    src/joystick/virtual/*.c
    src/loadso/dlopen/*.c
    src/locale/*.c
    src/locale/android/*.c
    src/main/*.c
    src/main/generic/*.c
    src/misc/*.c
    src/misc/android/*.c
    src/notification/*.c
    src/notification/dummy/*.c
    src/power/*.c
    src/power/android/*.c
    src/process/*.c
    src/process/dummy/*.c
    src/filesystem/*.c
    src/filesystem/android/*.c
    src/filesystem/posix/*.c
    src/sensor/*.c
    src/sensor/android/*.c
    src/sensor/dummy/*.c
    src/render/*.c
    src/render/*/*.c
    src/stdlib/*.c
    src/storage/*.c
    src/storage/generic/*.c
    src/thread/*.c
    src/thread/pthread/*.c
    src/time/*.c
    src/time/unix/*.c
    src/timer/*.c
    src/timer/unix/*.c
    src/tray/*.c
    src/tray/dummy/*.c
    src/video/*.c
    src/video/android/*.c
    src/video/yuv2rgb/*.c
    # src/video/arm 是 SVE2 快速 blit；clang 15 + 我们借的 resource-dir 编不过，
    # 且只是运行期可选加速，去掉后走通用 blit。
)

set(SDL_SOURCES)
foreach(_glob IN LISTS SDL_GLOBS)
    file(GLOB _files CONFIGURE_DEPENDS ${SDL_SRC}/${_glob})
    list(APPEND SDL_SOURCES ${_files})
endforeach()

list(REMOVE_DUPLICATES SDL_SOURCES)

add_library(SDL3 SHARED ${SDL_SOURCES})
set_target_properties(SDL3 PROPERTIES
    C_STANDARD 99
    CXX_STANDARD 17
    OUTPUT_NAME "SDL3"
)
target_compile_definitions(SDL3 PRIVATE
    USING_GENERATED_CONFIG_H
    GL_GLEXT_PROTOTYPES
    SDL_BUILDING_LIBRARY
    # 本机 clang 15 编不了 SDL 的 SVE2 blit（arm_sve.h 与 target 属性不匹配），
    # 关掉后 SDL 用 NEON/通用 blit。若打开会留下未定义的 Blit*SVE2 符号。
    SDL_DISABLE_SVE2
)
target_compile_options(SDL3 PRIVATE -Wall -Wno-unused-parameter -Wno-sign-compare)
# NDK 的 libc++_shared 不带 unwinder；用 NDK 的 libunwind.a 静态补上，
# 否则 _Unwind_Resume 在 dlopen 时解析失败。
set(ANDROID_UNWIND "${XYJ_ANDROID_SYSROOT}/usr/lib/aarch64-linux-android/libunwind.a")
if(NOT EXISTS ${ANDROID_UNWIND})
    message(FATAL_ERROR "缺少 NDK libunwind.a：${ANDROID_UNWIND}")
endif()

target_link_libraries(SDL3 PRIVATE
    dl GLESv1_CM GLESv2 OpenSLES log android m ${ANDROID_UNWIND}
)

# ---------------------------------------------------------------------------
# A3：OpenSWD3e -> libmain.so（SDLActivity 的 getMainSharedObject 默认值）
# ---------------------------------------------------------------------------
file(GLOB_RECURSE A3_SOURCES CONFIGURE_DEPENDS ${A3_SRC}/src/*.cpp)
list(FILTER A3_SOURCES EXCLUDE REGEX "_win\\.cpp$")

set(A3_GENERATED ${CMAKE_BINARY_DIR}/generated)
set(SWD3_DIAGNOSTICS false)
configure_file(${A3_SRC}/src/core/build_options.h.in ${A3_GENERATED}/core/build_options.h @ONLY)

add_library(main SHARED ${A3_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/jni/android_input.cpp)
set_target_properties(main PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    PREFIX ""
    OUTPUT_NAME "libmain"
)
target_include_directories(main PRIVATE
    ${A3_SRC}/src
    ${A3_GENERATED}
    ${TOMLPP_DIR}
    ${A3_SHIMS}
    ${FFMPEG_ROOT}/include
    ${SDL_SRC}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SDL3
)
target_compile_options(main PRIVATE
    -Wall -Wno-unused-parameter
    -fno-strict-aliasing
    -ffp-contract=off
)
target_compile_definitions(main PRIVATE TOML_EXCEPTIONS=0)
target_link_libraries(main PRIVATE
    SDL3
    ${FFMPEG_ROOT}/lib/libavformat.so
    ${FFMPEG_ROOT}/lib/libavcodec.so
    ${FFMPEG_ROOT}/lib/libavutil.so
    ${FFMPEG_ROOT}/lib/libswscale.so
    ${FFMPEG_ROOT}/lib/libswresample.so
    log android dl m ${ANDROID_UNWIND}
)
