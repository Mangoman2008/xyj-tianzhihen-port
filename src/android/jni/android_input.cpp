// ---------------------------------------------------------------------------
// Android 屏幕手柄 → SDL 事件队列
//
// 手机没有键盘，而 A3 的走路/对话/战斗/菜单全部走键盘（方向键、Enter、Esc）。
// Java 侧的 ControlPad 通过 JNI 调这里，往 SDL 队列里塞 SDL_EVENT_KEY_DOWN/UP；
// 引擎的 InputDevice 按 SDL_Scancode 转 DIK 扫描码，和真键盘完全同一条路径。
//
// 和鸿蒙版 entry/src/main/cpp/vkey/vkey_napi.cpp 的做法一致：
//   · SDL_PushEvent 自带事件队列锁，可以从 UI 线程调用；
//   · event.key.key 必须用 SDL_GetKeyFromScancode 填好，A3 的 Esc/F8 判断读 keycode；
//   · event.key.windowID = 0 表示交给焦点窗口。
// ---------------------------------------------------------------------------
#include <android/log.h>
#include <jni.h>

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstring>

namespace
{

constexpr const char* kTag = "XYJ/INPUT";

bool PushKey(int scancode, bool down)
{
    if (SDL_WasInit(SDL_INIT_EVENTS) == 0)
    {
        return false;
    }

    if (scancode < 0 || scancode >= SDL_SCANCODE_COUNT)
    {
        return false;
    }

    SDL_Event event = {};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.windowID = 0;
    event.key.which = 0;
    event.key.scancode = static_cast<SDL_Scancode>(scancode);
    event.key.key = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode), SDL_KMOD_NONE, true);
    event.key.mod = SDL_KMOD_NONE;
    event.key.raw = 0;
    event.key.down = down;
    event.key.repeat = false;

    const bool pushed = SDL_PushEvent(&event);
    __android_log_print(
        ANDROID_LOG_DEBUG,
        kTag,
        "scancode=%d key=%d down=%d pushed=%d",
        scancode,
        static_cast<int>(event.key.key),
        down ? 1 : 0,
        pushed ? 1 : 0
    );
    return pushed;
}

}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_xyj_tianzhihen_GameActivity_nativeKey(JNIEnv*, jclass, jint scancode, jboolean down)
{
    PushKey(scancode, down != JNI_FALSE);
}

// 内置键盘的字符 → SDL_EVENT_TEXT_INPUT；引擎的 Game::TypeText 直接收下，
// 不需要 SDL_StartTextInput，也就不碰系统输入法。
extern "C" JNIEXPORT void JNICALL
Java_com_xyj_tianzhihen_GameActivity_nativeSendText(JNIEnv* env, jclass, jstring text)
{
    if (text == nullptr || SDL_WasInit(SDL_INIT_EVENTS) == 0)
    {
        return;
    }

    const char* utf8 = env->GetStringUTFChars(text, nullptr);
    if (utf8 == nullptr)
    {
        return;
    }

    // SDL_TextInputEvent.text 是 const char*：事件队列只存指针，缓冲区必须在处理前一直有效。
    // 用 64 个静态槽轮转（一次输入角色名远小于 64 个字符），避免每次 malloc/free。
    static char textBuffers[64][64];
    static unsigned textIndex = 0;
    char* slot = textBuffers[textIndex++ % 64];
    std::snprintf(slot, sizeof(textBuffers[0]), "%s", utf8);

    SDL_Event event = {};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = slot;
    SDL_PushEvent(&event);
    env->ReleaseStringUTFChars(text, utf8);
}
