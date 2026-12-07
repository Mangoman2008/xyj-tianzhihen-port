cmake_minimum_required(VERSION 3.16)
project(tianzhihen_ohos)

# ---------------------------------------------------------------------------
# a3 开关（OpenSWD3e 移植试验）
#
#   默认 OFF：libmain.so 仍由 engine/ 的「天之痕」代码编出，行为与之前完全一致。
#   ON      ：libmain.so 改由 tools/data/stats/a3ohos_probe/ohos_app 编出（OpenSWD3e）。
#
#   怎么打开（两种，都不用改本文件）：
#     1) 环境变量：XYJ_A3=ON devecocli build ...      （下一节读环境变量）
#     2) 命令行：  -DXYJ_A3=ON（加进 build-profile.json5 的 externalNativeOptions.arguments）
#
#   注意：CMake 的缓存里若已有 XYJ_A3=OFF，切 ON 前要清 entry/.cxx 的对应构建目录；
#         用环境变量方式时本文件每次 configure 都重新读环境变量，只要 hvigor 重跑 cmake 即可。
# ---------------------------------------------------------------------------
if(NOT DEFINED XYJ_A3)
    if(DEFINED ENV{XYJ_A3} AND "$ENV{XYJ_A3}" MATCHES "^(OFF|off|0)$")
        set(XYJ_A3 OFF)   # 回 B 线：XYJ_A3=OFF devecocli build（先清 entry/.cxx）
    else()
        set(XYJ_A3 ON)    # 2026-12-06 主线切到 A3（原版逻辑 + PC 原版界面，已在鸿蒙 PC 跑通）
    endif()
endif()
message(STATUS "XYJ_A3 = ${XYJ_A3}")

set(NATIVEAPP_ROOT_PATH ${CMAKE_CURRENT_SOURCE_DIR})
set(PROJECT_ROOT ${NATIVEAPP_ROOT_PATH}/../../../..)
set(THIRDPARTY_DIR ${PROJECT_ROOT}/thirdparty)
set(ENGINE_DIR ${PROJECT_ROOT}/engine)

# ---------------------------------------------------------------------------
# SDL3
# ---------------------------------------------------------------------------
# 工具链把 CMAKE_TRY_COMPILE_TARGET_TYPE 设成 STATIC_LIBRARY，探测退化为「只编译」，
# SDL 会误判 OHOS musl 有 sem_clockwait（头里无声明、libc 无符号）→ 共享库链接 undefined symbol。
# 直接钉死探测结果（与 a3ohos_probe/ohos_build/CMakeLists.txt 一致）。
set(COMPILER_HAS_SEM_CLOCKWAIT    OFF CACHE BOOL "" FORCE)
set(COMPILER_HAS_SEM_CLOCKWAIT_NP OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL DOCS TRUE CACHE BOOL "" FORCE)
add_subdirectory(${THIRDPARTY_DIR}/SDL ${CMAKE_CURRENT_BINARY_DIR}/SDL-build EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# 虚拟按键注入（手机/平板触屏的屏幕手柄）
#
#   ArkTS 里 import 'libxyjvkey.so' 拿到的 napi 模块，只有一个 sendVirtualKey(scancode, down)：
#   往 SDL 事件队列里塞 SDL_EVENT_KEY_DOWN/UP，引擎（libmain.so）轮询时就当键盘按下处理。
#   为什么不并进 libSDL3.so：那是 vendored 的 thirdparty 代码，见 vkey/vkey_napi.cpp 顶部说明。
#   输出目录与 libmain.so 一致，hvigor 会把这里编出来的 .so 一起打进 HAP。
# ---------------------------------------------------------------------------
add_library(xyjvkey SHARED vkey/vkey_napi.cpp)
set_target_properties(xyjvkey PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    PREFIX ""
    OUTPUT_NAME "libxyjvkey"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_compile_options(xyjvkey PRIVATE -Wall)
target_link_libraries(xyjvkey PRIVATE
    SDL3::SDL3
    # napi_* 符号来自系统的 libace_napi.z.so；SDL 自己是以 PRIVATE 方式链的，
    # 不会传到我们这里，所以要显式再链一次（hilog_ndk.z 给 OH_LOG_Print）。
    libace_napi.z.so
    hilog_ndk.z
)

# ---------------------------------------------------------------------------
# FFmpeg 7.1 (OHOS arm64 prebuilt) —— .bik 过场（Bink 1）与 a3 的音频/视频解码共用
# 5 个 .so 放在 entry/libs/arm64-v8a/，文件名必须是 SONAME 本身（带 .so.NN），
# 因为库之间 NEEDED 的是带版本号的名字。详见
#   tools/data/stats/bink_impl_probe/pack.md
# ---------------------------------------------------------------------------
set(FFMPEG_LIBS_DIR ${PROJECT_ROOT}/entry/libs/arm64-v8a)
set(FFMPEG_INCLUDE_DIR ${THIRDPARTY_DIR}/ffmpeg-ohos/include)

if(NOT EXISTS ${FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h)
    message(FATAL_ERROR
        "FFmpeg 头文件缺失：${FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h\n"
        "按 tools/data/stats/bink_impl_probe/pack.md 第 2 节把它们拷进 thirdparty/ffmpeg-ohos/include")
endif()

foreach(_bink_so
        "libavformat.so.61"
        "libavcodec.so.61"
        "libavutil.so.59"
        "libswscale.so.8"
        "libswresample.so.5")
    if(NOT EXISTS ${FFMPEG_LIBS_DIR}/${_bink_so})
        message(FATAL_ERROR
            "缺少 ${FFMPEG_LIBS_DIR}/${_bink_so}\n"
            "按 tools/data/stats/bink_impl_probe/pack.md 第 1 节从\n"
            "wiliwili/ohos/entry/libs/arm64-v8a/ 拷 5 个 .so 过来（11,171,032 B）")
    endif()
endforeach()

# IMPORTED_LOCATION 指向带版本号的真文件，不要指向链接器用的 libavcodec.so，
# 也不要设 IMPORTED_SONAME：链接器会直接采用文件里的 SONAME 记 NEEDED。
add_library(ffmpeg_avformat SHARED IMPORTED)
set_target_properties(ffmpeg_avformat PROPERTIES
    IMPORTED_LOCATION ${FFMPEG_LIBS_DIR}/libavformat.so.61)
add_library(ffmpeg_avcodec SHARED IMPORTED)
set_target_properties(ffmpeg_avcodec PROPERTIES
    IMPORTED_LOCATION ${FFMPEG_LIBS_DIR}/libavcodec.so.61)
add_library(ffmpeg_avutil SHARED IMPORTED)
set_target_properties(ffmpeg_avutil PROPERTIES
    IMPORTED_LOCATION ${FFMPEG_LIBS_DIR}/libavutil.so.59)
add_library(ffmpeg_swscale SHARED IMPORTED)
set_target_properties(ffmpeg_swscale PROPERTIES
    IMPORTED_LOCATION ${FFMPEG_LIBS_DIR}/libswscale.so.8)
add_library(ffmpeg_swresample SHARED IMPORTED)
set_target_properties(ffmpeg_swresample PROPERTIES
    IMPORTED_LOCATION ${FFMPEG_LIBS_DIR}/libswresample.so.5)

if(XYJ_A3)
    # -----------------------------------------------------------------------
    # a3：OpenSWD3e -> libmain.so
    # 子工程自己 glob 源码、建 main 目标、链接 SDL3::SDL3 与上面 5 个 FFmpeg 目标。
    # 说明见 tools/data/stats/a3ohos_probe/integration.md
    # -----------------------------------------------------------------------
    message(STATUS "XYJ_A3: building OpenSWD3e as libmain.so")
    add_subdirectory(
        ${PROJECT_ROOT}/tools/data/stats/a3ohos_probe/ohos_app
        ${CMAKE_CURRENT_BINARY_DIR}/a3
    )
else()
    # -------------------------------------------------------------------
    # TianZhiHen engine runtime -> libmain.so (SDL dlopen()s it and calls SDL_main)
    # -------------------------------------------------------------------
    file(GLOB ENGINE_SOURCES ${ENGINE_DIR}/src/*.cpp)

    add_library(main SHARED
        ${ENGINE_SOURCES}
        ${THIRDPARTY_DIR}/minilzo/minilzo.c
    )

    set_target_properties(main PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )

    target_include_directories(main PRIVATE
        ${ENGINE_DIR}/src
        ${THIRDPARTY_DIR}/minilzo
        ${THIRDPARTY_DIR}/minimp3
        ${THIRDPARTY_DIR}/ffmpeg-ohos/include   # FFmpeg 7.1 头（OHOS SDK 里没有，必须自带）
    )

    target_compile_options(main PRIVATE -Wall)

    target_link_libraries(main PRIVATE
        SDL3::SDL3
        libability_runtime.so
        ffmpeg_avformat
        ffmpeg_avcodec
        ffmpeg_avutil
        ffmpeg_swscale
        ffmpeg_swresample
    )
endif()
