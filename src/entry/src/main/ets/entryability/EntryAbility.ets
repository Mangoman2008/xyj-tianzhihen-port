import { abilityAccessCtrl, AbilityConstant, UIAbility, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { window } from '@kit.ArkUI';
import { i18n } from '@kit.LocalizationKit';
import { inputMethod } from '@kit.IMEKit';
import { deviceInfo, BusinessError } from '@kit.BasicServicesKit';
import pointer from '@ohos.multimodalInput.pointer';
import sdl from 'libSDL3.so';
import vkey from 'libxyjvkey.so';
import { ShellState } from '../common/ShellState';

const DOMAIN = 0x0000;

// SDL_Scancode 的 F8（thirdparty/SDL/include/SDL3/SDL_scancode.h：F1=58 … F8=65）。
// A3 的 Game::HandleEvent 在 KEY_UP 上把 running 取反 —— 原版就有的暂停开关，这里借它停/恢复画面。
const SCAN_F8: number = 65;

// 回前台后第一次重开音频的延时、以及重试次数。
// 为什么先等 350ms：刚回到前台的一瞬间音频焦点还在系统手里，立刻 SDL_OpenAudioDeviceStream 会失败；
// 等系统把设备放回来再开，成功率明显高。失败就再等 600ms 重试，三次都失败就只写日志（游戏照常玩）。
const RESUME_FIRST_DELAY_MS: number = 350;
const RESUME_RETRY_DELAY_MS: number = 600;
const RESUME_TRIES: number = 3;

export default class EntryAbility extends UIAbility {
  onCreate(want: Want, launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(DOMAIN, 'TZH/STARTUP', '%{public}s', 'Handing control from ArkTS to native SDL.');
    try {
      sdl.provideArkTSObjects(this, abilityAccessCtrl.createAtManager(), i18n.System,
        pointer.setPointerVisibleSync, inputMethod.getController());
    } catch (e) {
      hilog.error(DOMAIN, 'TZH/STARTUP', '%{public}s', 'SDL bootstrap failed! Game will not start.');
    }
    hilog.info(DOMAIN, 'TZH/STARTUP', '%{public}s', 'Ability onCreate');
  }

  onDestroy(): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onDestroy');
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onWindowStageCreate');
    windowStage.loadContent('pages/Index', (err) => {
      if (err.code) {
        hilog.error(DOMAIN, 'TZH', 'Failed to load the content. Cause: %{public}s', JSON.stringify(err));
        return;
      }
      hilog.info(DOMAIN, 'TZH', '%{public}s', 'Succeeded in loading the content.');
    });
    this.applyImmersive(windowStage);
  }

  // 能力被系统"恢复"（比如从最近任务回来）时走的是 onWindowStageRestore 而不是 onWindowStageCreate，
  // 沉浸式同样要做一次，否则恢复出来的窗口会带着系统栏。
  onWindowStageRestore(windowStage: window.WindowStage): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onWindowStageRestore');
    this.applyImmersive(windowStage);
  }

  onWindowStageDestroy(): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onWindowStageDestroy');
  }

  onForeground(): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onForeground');
    // 为什么只对手机/平板做：2in1（鸿蒙 PC）是窗口化的，任务要求窗口行为保持原样；而且 PC 上前台/后台
    // 切换不涉及音频设备被系统收走的问题。
    if (deviceInfo.deviceType === '2in1') {
      return;
    }
    if (!ShellState.engineStarted) {
      return; // 启动页/还没点「开始游戏」：没有引擎要唤醒，注入 F8 也没人处理
    }
    this.resumeAudioWithRetry(0);
  }

  onBackground(): void {
    hilog.info(DOMAIN, 'TZH', '%{public}s', 'Ability onBackground');
    if (deviceInfo.deviceType === '2in1') {
      return;
    }
    if (!ShellState.engineStarted) {
      return;
    }
    // 为什么：退后台后 SDL_main 线程照跑（30fps 渲染 + 出声），既费电，又容易被系统当成后台耗电进程杀掉
    // （进程一没，没存的进度就丢）。A3 自带 F8 暂停开关，注入一次就能停帧；声音同时停掉，
    // 免得设备被系统收走时混音线程还在往旧流里写。
    try {
      vkey.setAudioPaused(true);
      this.tapKey(SCAN_F8);
      ShellState.pausedByShell = true;
      hilog.info(DOMAIN, 'XYJ/LIFE', '%{public}s', 'background: audio paused, F8 injected (game paused)');
    } catch (e) {
      hilog.error(DOMAIN, 'XYJ/LIFE', 'background pause failed: %{public}s', JSON.stringify(e));
    }
  }

  /**
   * 回前台恢复：先重开音频（三级降级），再还原被我们暂停的画面。
   * 音频那三级见 entry/src/main/cpp/vkey/vkey_napi.cpp 的 resumeAudio：
   *   (a) 游戏自己的 A3OHOS_ReopenAudio（关掉再打开 SDL 音频设备）；
   *   (b) 拿不到钩子时退化成暂停/恢复一次播放设备；
   *   (c) 都不行就只写日志，保证游戏继续能玩。
   */
  private resumeAudioWithRetry(attempt: number): void {
    const delay: number = attempt === 0 ? RESUME_FIRST_DELAY_MS : RESUME_RETRY_DELAY_MS;
    setTimeout(() => {
      let resumed: boolean = false;
      try {
        resumed = vkey.resumeAudio();
      } catch (e) {
        resumed = false;
        hilog.error(DOMAIN, 'XYJ/LIFE', 'resumeAudio threw: %{public}s', JSON.stringify(e));
      }
      hilog.info(DOMAIN, 'XYJ/LIFE', 'resumeAudio attempt=%{public}d opened=%{public}d',
        attempt + 1, resumed ? 1 : 0);

      if (!resumed && attempt + 1 < RESUME_TRIES) {
        this.resumeAudioWithRetry(attempt + 1);
        return;
      }
      if (!resumed) {
        // (c) 最差情况：这次没恢复声音。游戏画面与操作不受影响，日志留证方便下次定位。
        hilog.warn(DOMAIN, 'XYJ/LIFE', '%{public}s',
          'audio not resumed after retries; the game keeps running without sound');
        try {
          vkey.setAudioPaused(false);
        } catch (e) {
          hilog.error(DOMAIN, 'XYJ/LIFE', 'unpause failed: %{public}s', JSON.stringify(e));
        }
      }
      this.resumeGameIfShellPaused();
    }, delay);
  }

  /** 后台是我们按的 F8 才恢复画面；玩家自己按过的 F8 不动，免得"一进前台游戏自己跑了"。 */
  private resumeGameIfShellPaused(): void {
    if (!ShellState.pausedByShell) {
      return;
    }
    ShellState.pausedByShell = false;
    this.tapKey(SCAN_F8);
    hilog.info(DOMAIN, 'XYJ/LIFE', '%{public}s', 'foreground: F8 injected (game resumed)');
  }

  /** F8 在 KEY_UP 上生效；down+up 一起发即可（不像走路那种"按住"状态需要通过轮询等一帧）。 */
  private tapKey(scancode: number): void {
    vkey.sendVirtualKey(scancode, true);
    vkey.sendVirtualKey(scancode, false);
  }

  /**
   * 沉浸式（只在手机/平板上做）：
   *   - setWindowLayoutFullScreen(true)：页面按整块屏布局，不再给状态栏/导航条留位置；
   *   - setWindowSystemBarEnable([])：把状态栏和导航条收起来，游戏画面铺满，也不再露出白色系统栏。
   * 两个都失败也不影响游戏（最多维持原来的安全区布局），所以 catch 里只记日志。
   */
  private applyImmersive(windowStage: window.WindowStage): void {
    if (deviceInfo.deviceType === '2in1') {
      hilog.info(DOMAIN, 'XYJ/UI', '%{public}s', 'immersive skipped (2in1 keeps the window as it was)');
      return;
    }
    try {
      const win: window.Window = windowStage.getMainWindowSync();
      win.setWindowLayoutFullScreen(true).then(() => {
        // 先按单个栏关（setWindowSystemBarEnable 在非全屏/非最大化窗口下不生效，见 Index.ets 同名方法的注释）
        return win.setSpecificSystemBarEnabled('status', false, true).catch((e: BusinessError) => {
          hilog.error(DOMAIN, 'XYJ/UI', 'specific:status failed code=%{public}d', e.code);
        });
      }).then(() => {
        return win.setWindowSystemBarEnable([]);
      }).then(() => {
        hilog.info(DOMAIN, 'XYJ/UI', '%{public}s', 'immersive fullscreen on (status and navigation bars hidden)');
        // 系统栏已经藏掉，再把它们的底色/图标色也钉成游戏色：某些机型/形态下栏体只是隐藏一会儿
        // 又回来（比如下拉通知后），回来时也是暗底金字，不会闪白。
        return win.setWindowSystemBarProperties({
          statusBarColor: '#000000',
          navigationBarColor: '#000000',
          statusBarContentColor: '#e8c98a',
          navigationBarContentColor: '#e8c98a'
        });
      }).catch((e: BusinessError) => {
        hilog.error(DOMAIN, 'XYJ/UI', 'immersive failed: %{public}s', JSON.stringify(e));
        // 藏不掉系统栏时退一步：至少把白色换成暗底（游戏画面上下不再露出白条）
        win.setWindowSystemBarProperties({
          statusBarColor: '#000000',
          navigationBarColor: '#000000',
          statusBarContentColor: '#e8c98a',
          navigationBarContentColor: '#e8c98a'
        }).catch((e2: BusinessError) => {
          hilog.error(DOMAIN, 'XYJ/UI', 'system bar colors failed: %{public}s', JSON.stringify(e2));
        });
      });
    } catch (e) {
      hilog.error(DOMAIN, 'XYJ/UI', 'immersive threw: %{public}s', JSON.stringify(e));
    }
  }
}
