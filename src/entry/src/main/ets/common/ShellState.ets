// 外壳（pages/Index.ets）与 EntryAbility 之间共享的最小状态。
//
// 为什么单独放一个文件：UIAbility 的生命周期回调（onBackground/onForeground）在 Index 页面之外，
// 但它需要知道"游戏是否已经起来""当前是不是我们按的 F8 暂停"。用 ArkUI 的 AppStorage 也能做，
// 但那要求两边都持有 ArkUI 上下文；这里只放两个纯数据字段，谁都能读，不牵扯状态管理框架。

export class ShellState {
  /** 「开始游戏」点过、引擎已经在跑（EntryAbility 据此决定要不要在后台暂停）。 */
  static engineStarted: boolean = false;

  /** 后台时是我们注入的 F8 把画面停住的 —— 回前台要还原，避免和玩家自己按的 F8 打架。 */
  static pausedByShell: boolean = false;

  /** 注入 F8 暂停/恢复时用的最短按住（引擎一帧 35ms，<35ms 的点击 Controls::Update 轮询不到；F8 走事件不走轮询，
   *  但保持和虚拟手柄一致，免得以后有人把这条路径改成按键扫描）。 */
  static readonly keyHoldMs: number = 90;
}
