// 手机触屏虚拟手柄 → 引擎按键注入
//
// scancode 直接用 SDL 的 SDL_Scancode 数值（不是 DIK、不是 keycode）：
//   A3 的 WindowInputDevice::HandleEvent 用 ScanCodeOf(event.key.scancode) 转成 DIK 扫描码，
//   所以这里给 SDL 扫描码，和真键盘走完全同一条路。
//   常用值：↑82 ↓81 ←80 →79 Enter40 Esc41 Space44 F8=65（见 SDL_scancode.h）
export const sendVirtualKey: (scancode: number, down: boolean) => boolean;

// 引擎（SDL 事件子系统）是否已就绪；false 时 sendVirtualKey 会直接返回 false。
export const virtualKeysReady: () => boolean;

// 重新打开游戏（libmain.so）的 SDL 音频输出，用于"切后台再回来声音回不来"。
// 优先走游戏的 A3OHOS_ReopenAudio；拿不到钩子时退化成暂停/恢复一次播放设备。
// 返回 true 表示这次确实重开了（或踢动了）音频输出；false 表示没有游戏/没有设备，游戏仍可正常玩。
export const resumeAudio: () => boolean;

// 暂停/恢复音频输出（进后台先停，回前台重开前也先停一下）。返回 true 表示命令送到了游戏。
export const setAudioPaused: (paused: boolean) => boolean;
