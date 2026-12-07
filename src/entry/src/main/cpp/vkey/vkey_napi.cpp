// 虚拟按键注入（手机/平板触屏 → 游戏）
//
// 为什么单独做一个 napi 模块（而不是塞进 libSDL3.so 的 provideArkTSObjects）：
//   · provideArkTSObjects 注册在 SDL 自己的 napi 模块里（modname "SDL3"，见
//     thirdparty/SDL/src/core/openharmony/SDL_openharmony.c 的 SDL_Init_Native_Interfaces），
//     要往那里加函数就得改 thirdparty/SDL（vendored），以后升级 SDL 会丢补丁。
//   · 这里新建一个只依赖 SDL3 的小 .so（libxyjvkey.so），ArkTS 侧 import 它即可；
//     它调 SDL_PushEvent，和游戏在同一个进程里，SDL 的事件队列自带锁，跨线程安全。
//
// 为什么用 SDL_PushEvent 而不是模拟平台按键：
//   OHOS 上注入到系统层的按键不会进 SDL（见交接文档「键盘注意」），而 SDL 的 XComponent 已经有
//   RegisterKeyEventCallback，但那条路要求按键真的来自系统输入。直接往 SDL 事件队列里塞
//   SDL_EVENT_KEY_DOWN/UP，A3 的 Game::HandleEvent → WindowInputDevice::HandleEvent 就会像
//   收到真键盘一样更新 keys[]（它按 SDL_Scancode 转 DIK 扫描码），走路/确认/取消全部走原版逻辑。
//
// 线程：SDL_main 跑在 SDL 自己起的 "SDL_main" 线程（SDL_sysmain_runapp.c），ArkTS UI 线程调用本模块，
//       SDL_PushEvent 内部加 SDL_EventQ 的锁，是安全的。

#include <cstdint>

#include <dlfcn.h>

#include <napi/native_api.h>
#include <SDL3/SDL.h>
#include <hilog/log.h>

namespace
{

constexpr const char* kLogTag = "XYJ/VKEY";
constexpr uint32_t kLogDomain = 0x0000;

// 引擎没起来（SDL_Init 之前 / 已经退出）时不要碰事件队列：
// 这个模块的构造函数在 ArkTS import 时就跑了，那时 SDL 可能还没初始化。
bool EventQueueReady()
{
    return SDL_WasInit(SDL_INIT_EVENTS) != 0;
}

bool PushKey(int32_t scancode, bool down)
{
    if (!EventQueueReady())
    {
        return false;
    }

    if (scancode < 0 || scancode >= SDL_SCANCODE_COUNT)
    {
        OH_LOG_Print(LOG_APP, LOG_WARN, kLogDomain, kLogTag, "scancode %{public}d out of range", scancode);
        return false;
    }

    SDL_Event event = {};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.windowID = 0;  // 0 = 送给焦点窗口（SDL 会把没有窗口的事件交给焦点窗口那一侧）
    event.key.which = 0;     // 0 = 键盘 0 号；A3 不读这个字段
    event.key.scancode = static_cast<SDL_Scancode>(scancode);
    // A3 的 ESC/F8/P 判断用的是 keycode（event.key.key），所以这里必须按当前键盘布局把 scancode 翻成 keycode，
    // 不能留 0，否则「取消/暂停」这类按 keycode 判的分支不生效。
    event.key.key = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode), SDL_KMOD_NONE, true);
    event.key.mod = SDL_KMOD_NONE;
    event.key.raw = 0;
    event.key.down = down;
    event.key.repeat = false;

    const bool pushed = SDL_PushEvent(&event);

    // 每次按键都留一行日志：手机上没有键盘，出了问题只能靠 hilog 判断注入到底有没有到引擎。
    OH_LOG_Print(
        LOG_APP,
        LOG_INFO,
        kLogDomain,
        kLogTag,
        "key scancode=%{public}d keycode=%{public}d down=%{public}d pushed=%{public}d",
        static_cast<int>(scancode),
        static_cast<int>(event.key.key),
        down ? 1 : 0,
        pushed ? 1 : 0
    );

    return pushed;
}

// sendVirtualKey(scancode: number, down: boolean): boolean
napi_value SendVirtualKey(napi_env env, napi_callback_info info)
{
    size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    napi_value undefined = nullptr;

    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc < 2)
    {
        OH_LOG_Print(LOG_APP, LOG_WARN, kLogDomain, kLogTag, "sendVirtualKey needs (scancode, down)");
        napi_get_boolean(env, false, &undefined);
        return undefined;
    }

    int32_t scancode = 0;
    bool down = false;

    if (napi_get_value_int32(env, argv[0], &scancode) != napi_ok ||
        napi_get_value_bool(env, argv[1], &down) != napi_ok)
    {
        OH_LOG_Print(LOG_APP, LOG_WARN, kLogDomain, kLogTag, "sendVirtualKey got wrong argument types");
        napi_get_boolean(env, false, &undefined);
        return undefined;
    }

    napi_value result = nullptr;
    napi_get_boolean(env, PushKey(scancode, down), &result);
    return result;
}

// virtualKeysReady(): boolean —— ArkTS 在进入游戏后可以问一次，方便日志/兜底提示。
napi_value VirtualKeysReady(napi_env env, napi_callback_info info)
{
    (void)info;
    napi_value result = nullptr;
    napi_get_boolean(env, EventQueueReady(), &result);
    return result;
}

// ---------------------------------------------------------------------------
// 音频恢复（切后台再回来声音没了）
//
// 现象：鸿蒙把应用切到后台后会把音频设备从进程里收走（OHAudio 的流失效），SDL 并不知道，回来之后
//       music/sound 全都没输出，但画面正常。
// 修法分三级（对应任务里的 a/b/c）：
//   (a) 首选：让游戏自己把 SDL 音频输出关掉再打开（Game::ReopenAudio → AudioDevice::ReopenOutput）。
//       游戏在 libmain.so 里，SDL 运行时才 dlopen 它，链接期不存在，所以这里用 dlsym 找它导出的
//       A3OHOS_ReopenAudio（见 work/OpenSWD3e/src/platform/host_hooks.cpp）。RTLD_NOLOAD 只取已加载的句柄，
//       不会把 libmain.so 再加载一遍，也不会在游戏没起来时凭空造一个。
//   (b) 拿不到钩子（旧包 / 钩子缺失）时退一步：把 SDL 现有的播放设备暂停再恢复一次（等于一次热插拔踢动），
//       有时能让 ohaudio 重新接上；不销毁任何流，所以不会把游戏手里的指针弄悬空。
//   (c) 连设备都没有：只写日志、返回 false，绝不重新初始化 SDL 音频子系统 —— 那会释放游戏正在用的
//       SDL_AudioStream，下一次回调就崩，违背"最差也要保证游戏继续能玩"。
// ---------------------------------------------------------------------------

using ReopenAudioFn = int (*)();
using PauseAudioFn = int (*)(int);

// libmain.so 是 SDL 用 dlopen("libmain.so") 在运行时加载的（SDL_sysmain_runapp.c 里写死），所以只能按名字找。
// 句柄缓存起来：找到了就不再查；没找到也别缓存空，下一次调用（游戏起来之后）还能再找。
void* MainLibrary()
{
    static void* handle = nullptr;

    if (handle == nullptr)
    {
        handle = dlopen("libmain.so", RTLD_NOW | RTLD_NOLOAD);
    }

    return handle;
}

template <typename Fn>
Fn MainHook(const char* name)
{
    void* handle = MainLibrary();

    if (handle == nullptr)
    {
        return nullptr;
    }

    return reinterpret_cast<Fn>(dlsym(handle, name));
}

// (b) 兜底：把每个播放设备暂停再恢复，不动流本身。
bool KickAudioDevices()
{
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0)
    {
        return false;
    }

    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    bool kicked = false;

    for (int i = 0; i < count; ++i)
    {
        SDL_PauseAudioDevice(devices[i]);
        SDL_ResumeAudioDevice(devices[i]);
        kicked = true;
    }

    if (devices != nullptr)
    {
        SDL_free(devices);
    }

    OH_LOG_Print(
        LOG_APP,
        LOG_INFO,
        kLogDomain,
        kLogTag,
        "audio kick: devices=%{public}d kicked=%{public}d",
        count,
        kicked ? 1 : 0
    );
    return kicked;
}

// resumeAudio(): boolean —— 外壳从后台回到前台时调用；true 表示这次确实重开了/踢动了音频输出。
napi_value ResumeAudio(napi_env env, napi_callback_info info)
{
    (void)info;
    bool resumed = false;

    const ReopenAudioFn reopen = MainHook<ReopenAudioFn>("A3OHOS_ReopenAudio");

    if (reopen != nullptr)
    {
        const int result = reopen();
        resumed = result != 0;
        OH_LOG_Print(
            LOG_APP,
            LOG_INFO,
            kLogDomain,
            kLogTag,
            "resumeAudio: game hook result=%{public}d",
            result
        );
    }
    else
    {
        // (b)/(c)：游戏钩子不在（理论上不会发生，除非 HAP 里的 libmain.so 是很旧的构建）。
        resumed = KickAudioDevices();
        OH_LOG_Print(
            LOG_APP,
            LOG_WARN,
            kLogDomain,
            kLogTag,
            "resumeAudio: no game hook, device kick=%{public}d",
            resumed ? 1 : 0
        );
    }

    if (!resumed)
    {
        // (c) 明确留一行：画面/操作照常，只是这次没恢复声音。外壳据此重试若干次。
        OH_LOG_Print(
            LOG_APP,
            LOG_WARN,
            kLogDomain,
            kLogTag,
            "resumeAudio: audio not resumed, the game keeps running without sound"
        );
    }

    napi_value value = nullptr;
    napi_get_boolean(env, resumed, &value);
    return value;
}

// setAudioPaused(paused): boolean —— 进后台先停声音（配合外壳注入的 F8 暂停），回前台重开前也先停一下。
napi_value SetAudioPaused(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool paused = false;

    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc < 1 ||
        napi_get_value_bool(env, argv[0], &paused) != napi_ok)
    {
        OH_LOG_Print(LOG_APP, LOG_WARN, kLogDomain, kLogTag, "setAudioPaused needs (paused)");
        napi_value value = nullptr;
        napi_get_boolean(env, false, &value);
        return value;
    }

    const PauseAudioFn pause = MainHook<PauseAudioFn>("A3OHOS_PauseAudio");
    bool applied = false;

    if (pause != nullptr)
    {
        applied = pause(paused ? 1 : 0) != 0;
    }

    OH_LOG_Print(
        LOG_APP,
        LOG_INFO,
        kLogDomain,
        kLogTag,
        "setAudioPaused paused=%{public}d applied=%{public}d",
        paused ? 1 : 0,
        applied ? 1 : 0
    );

    napi_value value = nullptr;
    napi_get_boolean(env, applied, &value);
    return value;
}

napi_value Init(napi_env env, napi_value exports)
{
    napi_property_descriptor desc[] = {
        {"sendVirtualKey", nullptr, SendVirtualKey, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"virtualKeysReady", nullptr, VirtualKeysReady, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"resumeAudio", nullptr, ResumeAudio, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setAudioPaused", nullptr, SetAudioPaused, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
    OH_LOG_Print(LOG_APP, LOG_INFO, kLogDomain, kLogTag, "napi module loaded");
    return exports;
}

}  // namespace

// 模块名必须和文件名对上：libxyjvkey.so ←→ "xyjvkey"（ArkTS 侧 import 'libxyjvkey.so'）。
static napi_module g_vkey_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "xyjvkey",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterVKeyNapiModule(void)
{
    napi_module_register(&g_vkey_module);
}
