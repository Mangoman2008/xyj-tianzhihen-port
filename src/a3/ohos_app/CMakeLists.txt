# a3ohos_probe/ohos_app/CMakeLists.txt
#
# 把 OpenSWD3e（C++20 + SDL3 + FFmpeg）编成鸿蒙侧能被 SDL3 调起来的 libmain.so。
# 由 entry/src/main/cpp/CMakeLists.txt 在 XYJ_A3=ON 时 add_subdirectory 进来；
# 也可以被 standalone/ 的试验工程复用。
#
# 为什么目标名必须叫 main：
#   thirdparty/SDL/src/main/openharmony/SDL_sysmain_runapp.c 里写死了
#       dlopen("libmain.so") + dlsym(lib, "SDL_main")
#   SDL3 在 OHOS 上把 `int main(...)` 宏成 `SDL_main`（见 SDL_main.h 的
#   SDL_PLATFORM_OPENHARMONY 分支 + SDL_MAIN_EXPORTED），所以只要把 OpenSWD3e 的
#   src/app/main.cpp 编进一个名为 libmain.so 的库，ArkTS 照原样 import libSDL3 就能跑，
#   ArkTS / XComponent 一行都不用改。
#
# 依赖：由父工程提供
#   SDL3::SDL3           —— add_subdirectory(thirdparty/SDL) 出来的 OHOS 版 SDL3
#   ffmpeg_avformat/...  —— entry/libs/arm64-v8a 下 5 个 OHOS .so 的 IMPORTED 目标

if(NOT TARGET SDL3::SDL3)
    message(FATAL_ERROR "a3: SDL3::SDL3 不存在——需要由父工程 add_subdirectory(thirdparty/SDL) 提供")
endif()

set(A3_ROOT      ${CMAKE_CURRENT_SOURCE_DIR})
get_filename_component(A3_SRC "${A3_ROOT}/../work/OpenSWD3e" ABSOLUTE)
set(A3_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(A3_SHIMS     "${A3_ROOT}/../shims/include")

if(NOT EXISTS ${A3_SRC}/src/app/main.cpp)
    message(FATAL_ERROR "a3: OpenSWD3e 源码不在 ${A3_SRC}")
endif()

# ---------------------------------------------------------------------------
# 源文件：src/**/*.cpp，排除 windows 专用实现（_win.cpp）
# main.cpp 必须编进来：它是 SDL_main 的入口。
# ---------------------------------------------------------------------------
file(GLOB_RECURSE A3_SOURCES CONFIGURE_DEPENDS
    ${A3_SRC}/src/*.cpp
    ${A3_SRC}/src/*.c)
list(FILTER A3_SOURCES EXCLUDE REGEX "_win\\.c(pp)?$")

# ---------------------------------------------------------------------------
# build_options.h（原工程由 CMakeLists configure_file 生成）
# ---------------------------------------------------------------------------
option(SWD3E_DIAGNOSTICS "Build the diagnostic logs (LogDiagnostic)" OFF)
if(SWD3E_DIAGNOSTICS)
    set(SWD3_DIAGNOSTICS true)
else()
    set(SWD3_DIAGNOSTICS false)
endif()
configure_file(${A3_SRC}/src/core/build_options.h.in
    ${A3_GENERATED}/core/build_options.h @ONLY)

# ---------------------------------------------------------------------------
add_library(main SHARED ${A3_SOURCES})

set_target_properties(main PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    PREFIX ""                 # 文件名必须正好是 libmain.so（SDL dlopen 的硬编码）
    OUTPUT_NAME "libmain"
    # 与原来的 engine 版 main 一样落在构建根目录，hvigor 从 obj/arm64-v8a/*.so 收集
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_include_directories(main PRIVATE
    ${A3_SRC}/src
    ${A3_GENERATED}
    ${A3_SHIMS}               # SDK 缺 <source_location>，用最小实现顶上
    ${A3_SRC}/third_party/src/tomlplusplus
)

# 父工程（entry/src/main/cpp/CMakeLists.txt）定义了 FFMPEG_INCLUDE_DIR；它建的 IMPORTED
# 目标只设了 IMPORTED_LOCATION，没有 INTERFACE_INCLUDE_DIRECTORIES，所以这里要显式带头路径。
if(DEFINED FFMPEG_INCLUDE_DIR)
    target_include_directories(main PRIVATE ${FFMPEG_INCLUDE_DIR})
else()
    get_filename_component(_a3_repo_root "${A3_ROOT}/../../../../.." ABSOLUTE)
    target_include_directories(main PRIVATE ${_a3_repo_root}/thirdparty/ffmpeg-ohos/include)
endif()

target_compile_options(main PRIVATE
    -Wall -Wno-unused-parameter
    -fno-strict-aliasing
    -ffp-contract=off
    # 注意：绝不加 -msse2 / -mfpmath=sse（那是原工程给 x86 的，aarch64 会报错）
)

target_compile_definitions(main PRIVATE
    TOML_EXCEPTIONS=0
)

# ---------------------------------------------------------------------------
# 依赖
# ---------------------------------------------------------------------------
target_link_libraries(main PRIVATE SDL3::SDL3)

# log_file.cpp 在 __OHOS__ 下用 OH_AbilityRuntime_ApplicationContextGetFilesDir 取应用沙箱目录
target_link_libraries(main PRIVATE ability_runtime)

foreach(_t ffmpeg_avformat ffmpeg_avcodec ffmpeg_avutil ffmpeg_swscale ffmpeg_swresample)
    if(TARGET ${_t})
        target_link_libraries(main PRIVATE ${_t})
    else()
        message(WARNING "a3: 没有 ${_t}，FFmpeg 相关的解码会链接失败")
    endif()
endforeach()

target_link_libraries(main PRIVATE m dl pthread)
