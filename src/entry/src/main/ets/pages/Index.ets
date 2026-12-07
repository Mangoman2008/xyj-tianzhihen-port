import { common } from '@kit.AbilityKit';
import { fileIo as fs, statfs } from '@kit.CoreFileKit';
import { http } from '@kit.NetworkKit';
import { zlib, BusinessError, deviceInfo } from '@kit.BasicServicesKit';
import { vibrator } from '@kit.SensorServiceKit';
import { window, KeyboardAvoidMode } from '@kit.ArkUI';
import vkey from 'libxyjvkey.so';
import { ShellState } from '../common/ShellState';

enum ResState {
  Checking = 0,
  Missing = 1,
  Downloading = 2,
  Extracting = 3,
  Ready = 4,
  Error = 5
}

// 多源下载：gh-proxy.com 镜像优先（实测支持 Range 且更快），直连 GitHub 兜底。
const DOWNLOAD_URLS: Array<string> = [
  'https://gh-proxy.com/https://github.com/kunruiw1991/tianzhihen-online/releases/download/tianzhihen-203/TianZhiHen-2.03-HDD.zip',
  'https://github.com/kunruiw1991/tianzhihen-online/releases/download/tianzhihen-203/TianZhiHen-2.03-HDD.zip'
];
const REQUIRED_FREE_BYTES: number = 3.5 * 1024 * 1024 * 1024;
const PROGRESS_UPDATE_INTERVAL_MS: number = 200;
const SEARCH_MAX_DEPTH: number = 4;
const MAX_AUTO_RETRY: number = 5;

// ---------------------------------------------------------------------------
// 触屏虚拟手柄 → 引擎按键注入
//
// 屏幕手柄不做任何「游戏逻辑」：按下就往 SDL 事件队列塞一个 KEY_DOWN，抬起塞 KEY_UP，
// 引擎（libmain.so 里的 A3）自己按 SDL 扫描码更新按键表 —— 和真键盘走同一条路，
// 所以走路、菜单连滚、对话推进都是原版行为，手机端不需要另写一套。
//
// 关于「长按连发」：A3 的走路是**按住**状态（Input::IsKeyDown），菜单光标是
// Controls::Update 的 heldFrames + menu.cpp 的 Repeating（按住 10 帧≈350ms 后自动连滚），
// 所以只要让键保持按下，长按就已经连发了；不需要在 ArkTS 里定时补发。
// ---------------------------------------------------------------------------

// SDL_Scancode（见 thirdparty/SDL/include/SDL3/SDL_scancode.h）
const SCAN_LEFT: number = 80;
const SCAN_RIGHT: number = 79;
const SCAN_UP: number = 82;
const SCAN_DOWN: number = 81;
const SCAN_ENTER: number = 40;   // 确认 / 开菜单 / 推进对话
const SCAN_ESCAPE: number = 41;  // 取消 / 关菜单 / 跳过影片
const SCAN_SPACE: number = 44;   // 原版 GameKeys::confirm 的默认键（战斗里 Enter 的按下会被复制成 Space）

// 最短按住时间：引擎一帧 35ms（Game::FrameInterval=0x23），一次点击若在 35ms 内就抬起，
// Controls::Update 一帧都轮询不到 —— 等于没按。留 90ms 保证跨过 2~3 帧。
const MIN_HOLD_MS: number = 90;

// 一个虚拟键：负责「按下即注入 / 抬起延后到最短按住时间」。
class VirtualKey {
  private readonly scancode: number;
  private pressedAt: number = 0;
  private upTimer: number = -1;

  constructor(scancode: number) {
    this.scancode = scancode;
  }

  press(): void {
    if (this.upTimer !== -1) {
      clearTimeout(this.upTimer);
      this.upTimer = -1;
    }
    this.pressedAt = Date.now();
    vkey.sendVirtualKey(this.scancode, true);
  }

  release(): void {
    const held: number = Date.now() - this.pressedAt;
    const remaining: number = MIN_HOLD_MS - held;
    if (remaining <= 0) {
      vkey.sendVirtualKey(this.scancode, false);
      return;
    }
    this.upTimer = setTimeout(() => {
      this.upTimer = -1;
      vkey.sendVirtualKey(this.scancode, false);
    }, remaining);
  }
}

// ---------------------------------------------------------------------------
// 视觉规范：外壳上的一切按钮都跟游戏内菜单同一套语言
//
// 游戏是水墨古风界面，菜单是"压暗的半透明底 + 细金边 + 宋/衬线字"，正文金色 #e8c98a。
// 上一版的四颗圆形箭头 + 四个通用胶囊按钮跟画面完全两个世界（用户反馈"不搭"），所以这里把
// 颜色/描边/字体收成常量，方向盘、动作键、右上角「⋯」菜单、修改器面板全部引用同一组常量。
// ---------------------------------------------------------------------------
const GOLD = '#e8c98a';          // 游戏内菜单同一支金色
const GOLD_BRIGHT = '#ffe9b8';
const GOLD_LINE = '#8ce8c98a';   // 描边（55% 不透明）
const GOLD_FAINT = '#33e8c98a';  // 方向盘/菜单分隔线这类辅助线
const PAD_FILL = '#5914100b';    // 暗色半透明底（约 35%）
const PAD_FILL_DEEP = '#e60f0c08';  // 面板底（90%，盖住游戏画面但不透白）
const INK = '#1a1408';           // 按下时（金底）的文字色
// 衬线字体族：系统里没有可用的中文衬线族（fontFamily('serif') 实测落到 HarmonyOS Sans，是黑体），
// 所以把 Noto Serif CJK TC 按"外壳用到的字"裁成 209KB 放进 rawfile，启动时注册成 XYJSerif。
// 为什么用 TC（繁体）：游戏内文字用的就是 Noto Serif CJK TC（font.bin 同一支字体），外壳跟着它才像一套 UI。
const SERIF = 'XYJSerif';

// 「確認」的短震动。
// 为什么 16ms：手感上是"嗒"一下，落在任务要求的 15~20ms 区间里；再长就拖沓，连点会糊成一片。
// 没有马达的机器、或权限被拒时 startVibration 的 Promise 会 reject —— 这里吞掉、只记一次日志，
// 绝不弹框、绝不打断游戏（任务要求"静默降级"）。
let vibratorMissing: boolean = false;

function buzz(): void {
  if (vibratorMissing) {
    return;
  }
  try {
    vibrator.startVibration({ type: 'time', duration: 16 }, { id: 0, usage: 'touch' })
      .catch((e: BusinessError) => {
        vibratorMissing = true;
        console.info('[pad] vibrator unavailable, silently skipped: ' + JSON.stringify(e));
      });
  } catch (e) {
    vibratorMissing = true;
    console.info('[pad] vibrator unavailable, silently skipped: ' + JSON.stringify(e));
  }
}

// 方向盘里的一格方向键。
// 只有它自己这块方矩形参与命中测试 —— 不能套一层铺满屏幕的容器，否则 XComponent 收不到游戏内的点击
// （上一轮踩过：铺满的透明 Stack 会把触摸全吃掉）。
@Component
struct DirKey {
  glyph: string = '';
  scancode: number = 0;
  side: number = 54;
  @State pressed: boolean = false;
  private hold: VirtualKey = new VirtualKey(0);

  aboutToAppear(): void {
    this.hold = new VirtualKey(this.scancode);
  }

  build() {
    Stack() {
      Text(this.glyph)
        .fontSize(this.side * 0.40)
        .fontColor(this.pressed ? INK : GOLD)
        .fontFamily(SERIF)
        .fontWeight(FontWeight.Medium)
    }
    .width(this.side)
    .height(this.side)
    .borderRadius(this.side / 2)
    // 按下时整格变金：反馈靠颜色 + 游戏里角色立刻动，不做动画（动画会在游戏画面上抢时序）
    .backgroundColor(this.pressed ? '#d9e8c98a' : '#26e8c98a')
    .focusable(false)
    .onTouch((event: TouchEvent) => {
      if (event.type === TouchType.Down) {
        this.pressed = true;
        this.hold.press();
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.pressed = false;
        this.hold.release();
      }
    })
  }
}

// 方向键的"方向盘"：一个圆 + 淡十字基准线 + 四个同尺寸同描边的方向格。
// 为什么这样：用户要求"四个方向键统一成同一套图形语言"，四颗各自为政的圆按钮看起来是四个按钮，
// 一个盘子里的四个方向符才像手柄；而且四个格子共用圆心与同一半径，斜着按也不会点空。
@Component
struct DirectionWheel {
  diameter: number = 168;

  build() {
    Stack() {
      // 内圈：让四个方向符读起来属于同一个盘
      Stack()
        .width(this.diameter * 0.54)
        .height(this.diameter * 0.54)
        .borderRadius(this.diameter * 0.27)
        .border({ width: 1, color: GOLD_FAINT })

      // 十字基准线（很淡）
      Column().width(1).height(this.diameter * 0.80).backgroundColor(GOLD_FAINT)
      Row().width(this.diameter * 0.80).height(1).backgroundColor(GOLD_FAINT)

      // 圆心
      Stack()
        .width(9)
        .height(9)
        .borderRadius(4.5)
        .backgroundColor(GOLD_LINE)

      DirKey({ glyph: '▲', scancode: SCAN_UP, side: 54 })
        .position({ x: (this.diameter - 54) / 2, y: 1 })
      DirKey({ glyph: '▼', scancode: SCAN_DOWN, side: 54 })
        .position({ x: (this.diameter - 54) / 2, y: this.diameter - 55 })
      DirKey({ glyph: '◄', scancode: SCAN_LEFT, side: 54 })
        .position({ x: 1, y: (this.diameter - 54) / 2 })
      DirKey({ glyph: '►', scancode: SCAN_RIGHT, side: 54 })
        .position({ x: this.diameter - 55, y: (this.diameter - 54) / 2 })
    }
    .width(this.diameter)
    .height(this.diameter)
    .borderRadius(this.diameter / 2)
    .backgroundColor(PAD_FILL)
    .border({ width: 1.6, color: GOLD_LINE })
    .focusable(false)
  }
}

// 右侧动作键（選單 / 取消 / 確認）。
// 竖排一列 + 金边衬线字，和游戏菜单的竖排条目同一套语言；「確認」最大、带双环，是主操作，
// 也是唯一带 16ms 震动的键（方向键连按太频繁，震动会变成噪音）。
@Component
struct ActionKey {
  label: string = '';
  scancode: number = SCAN_ENTER;
  diameter: number = 64;
  primary: boolean = false;
  @State pressed: boolean = false;
  private hold: VirtualKey = new VirtualKey(0);

  aboutToAppear(): void {
    this.hold = new VirtualKey(this.scancode);
  }

  build() {
    Stack() {
      if (this.primary) {
        Stack()
          .width(this.diameter)
          .height(this.diameter)
          .borderRadius(this.diameter / 2)
          .border({ width: 1, color: GOLD_FAINT })
      }
      Text(this.label)
        .fontSize(this.primary ? 19 : 15)
        .fontColor(this.pressed ? INK : GOLD)
        .fontFamily(SERIF)
        .fontWeight(this.primary ? FontWeight.Medium : FontWeight.Normal)
    }
    .width(this.diameter)
    .height(this.diameter)
    .borderRadius(this.diameter / 2)
    .backgroundColor(this.pressed ? '#d9e8c98a' : (this.primary ? '#8c1a1206' : PAD_FILL))
    .border({ width: this.primary ? 2 : 1.4, color: this.primary ? GOLD : GOLD_LINE })
    .focusable(false)
    .onTouch((event: TouchEvent) => {
      if (event.type === TouchType.Down) {
        this.pressed = true;
        if (this.primary) {
          buzz();
        }
        this.hold.press();
      } else if (event.type === TouchType.Up || event.type === TouchType.Cancel) {
        this.pressed = false;
        this.hold.release();
      }
    })
  }
}

@Entry
@Component
struct Index {
  @State resState: ResState = ResState.Checking;
  @State progressPct: number = 0;
  @State statusDetail: string = '';
  @State errorMsg: string = '';
  private appFiles: string = '';
  private zipPath: string = '';
  private gameRoot: string = '';
  private httpClient: http.HttpRequest | null = null;
  private zipFd: number = -1;
  private totalBytes: number = 0;
  private existingBytes: number = 0;
  private receivedBytes: number = 0;
  private lastUpdateMs: number = 0;
  private lastReceivedBytes: number = 0;
  private mainWindow: window.Window | null = null;
  private urlIndex: number = 0;
  private attempt: number = 0;
  private session: number = 0;

  aboutToAppear(): void {
    this.registerSerifFont();
    this.ensureFontAsset();
    this.ensureTitleAssets();
    this.ensureA3Assets();
    // 手机/平板没有键盘：默认拉起屏幕手柄；2in1（鸿蒙 PC）默认关掉，保持原来鼠标键盘的手感。
    // 设备类型来自系统属性，模拟器/PC 上是 "2in1"，手机 "phone"，平板 "tablet"。
    const deviceType: string = deviceInfo.deviceType;
    this.padVisible = deviceType !== '2in1' && deviceType !== 'tv';
    console.info('[pad] deviceType=' + deviceType + ' visible=' + this.padVisible);
    const context: common.UIAbilityContext = getContext(this) as common.UIAbilityContext;
    // 必须使用应用级 filesDir（与 C++ OH_AbilityRuntime_ApplicationContextGetFilesDir 一致）。
    this.appFiles = context.getApplicationContext().filesDir;
    this.zipPath = this.appFiles + '/TianZhiHen-2.03-HDD.zip';
    this.gameRoot = this.appFiles + '/game';
    // 下载/解压期间保持亮屏，避免应用退后台被挂起导致下载中断。
    window.getLastWindow(context).then((win: window.Window): void => {
      this.mainWindow = win;
      this.applyImmersive(win);
    }).catch((): void => {
      // 取不到窗口时跳过常亮设置与沉浸式
    });
    this.checkResources();
  }

  // 注册外壳用的衬线字体（见文件头的 SERIF 说明）。
  // 失败不致命：Text 会退回系统默认字体，界面照样能用，只记一行日志。
  private registerSerifFont(): void {
    try {
      this.getUIContext().getFont().registerFont({
        familyName: SERIF,
        familySrc: $rawfile('xyj_serif.ttf')
      });
      console.info('[ui] serif font registered: ' + SERIF);
    } catch (e) {
      console.error('[ui] serif font registration failed: ' + JSON.stringify(e));
    }
  }

  aboutToDisappear(): void {
    this.closeZipFile();
    this.cleanupHttp();
    this.setKeepScreenOn(false);
  }

  // ---------------------------------------------------------------------
  // resource discovery
  // ---------------------------------------------------------------------

  private checkResources(): void {
    this.resState = ResState.Checking;
    this.errorMsg = '';
    const gameDir: string = this.findGameDir();
    if (gameDir !== '') {
      this.resState = ResState.Ready;
      this.statusDetail = gameDir;
    } else {
      this.resState = ResState.Missing;
      this.statusDetail = '';
    }
  }

  private findGameDir(): string {
    if (this.dirHasMarker(this.gameRoot)) {
      return this.gameRoot;
    }
    const candidates: Array<string> = [
      this.gameRoot + '/swd3e',
      this.gameRoot + '/MAINDIR/swd3e',
      this.gameRoot + '/maindir/swd3e'
    ];
    for (let i = 0; i < candidates.length; i++) {
      if (this.dirHasMarker(candidates[i])) {
        return candidates[i];
      }
    }
    return this.searchGameDir(this.gameRoot, 0);
  }

  // 有界深度优先搜索，应对压缩包内未知的顶层布局。
  private searchGameDir(dir: string, depth: number): string {
    if (depth >= SEARCH_MAX_DEPTH) {
      return '';
    }
    let names: Array<string> = [];
    try {
      names = fs.listFileSync(dir);
    } catch (e) {
      return '';
    }
    for (let i = 0; i < names.length; i++) {
      const sub: string = dir + '/' + names[i];
      if (this.dirHasMarker(sub)) {
        return sub;
      }
    }
    for (let i = 0; i < names.length; i++) {
      const sub: string = dir + '/' + names[i];
      if (this.isDirectory(sub)) {
        const found: string = this.searchGameDir(sub, depth + 1);
        if (found !== '') {
          return found;
        }
      }
    }
    return '';
  }

  // 目录内直接存在 MAPS.dat 或 all_sys.tsw 即视为游戏数据目录（与 C++ 侧判定一致）。
  private dirHasMarker(dir: string): boolean {
    let names: Array<string> = [];
    try {
      names = fs.listFileSync(dir);
    } catch (e) {
      return false;
    }
    for (let i = 0; i < names.length; i++) {
      const lower: string = names[i].toLowerCase();
      if (lower === 'maps.dat' || lower === 'all_sys.tsw') {
        return true;
      }
    }
    return false;
  }

  private isDirectory(path: string): boolean {
    try {
      return fs.statSync(path).isDirectory();
    } catch (e) {
      return false;
    }
  }

  // ---------------------------------------------------------------------
  // download
  // ---------------------------------------------------------------------

  private beginDownload(): Promise<void> {
    this.attempt = 0;
    return this.checkFreeSpace()
      .then((): void => {
        this.retryNow();
      })
      .catch((e: BusinessError): void => {
        this.setError('下载失败：' + (e.message ? e.message : '未知错误'));
      });
  }

  // 磁盘空间预检：已有断点文件的部分不计入需求。
  private checkFreeSpace(): Promise<void> {
    return new Promise<void>((resolve, reject) => {
      let existing: number = 0;
      try {
        if (fs.accessSync(this.zipPath)) {
          existing = fs.statSync(this.zipPath).size;
        }
      } catch (e) {
        existing = 0;
      }
      const required: number = REQUIRED_FREE_BYTES - existing;
      if (required <= 0) {
        resolve();
        return;
      }
      statfs.getFreeSize(this.appFiles).then((freeBytes: number): void => {
        if (freeBytes < required) {
          reject(new Error('磁盘空间不足：还需约 ' + this.formatBytes(required) +
            '，当前可用 ' + this.formatBytes(freeBytes)) as BusinessError);
          return;
        }
        resolve();
      }).catch((): void => {
        // 空间查询失败不阻断下载，由后续写入自行报错。
        resolve();
      });
    });
  }

  private retryNow(): void {
    this.probeAndStart().catch((e: BusinessError): void => {
      this.handleDownloadError(e);
    });
  }

  // HEAD 探测：确定断点续传（206）还是重新完整下载（200），416 说明本地已完整。
  private probeAndStart(): Promise<void> {
    return new Promise<void>((resolve, reject) => {
      const url: string = DOWNLOAD_URLS[this.urlIndex];
      let existing: number = 0;
      try {
        if (fs.accessSync(this.zipPath)) {
          existing = fs.statSync(this.zipPath).size;
        }
      } catch (e) {
        existing = 0;
      }
      const probe: http.HttpRequest = http.createHttp();
      const options: http.HttpRequestOptions = {
        connectTimeout: 30000,
        readTimeout: 30000,
        method: http.RequestMethod.HEAD
      };
      if (existing > 0) {
        options.header = { 'Range': 'bytes=' + existing.toString() + '-' };
      }
      probe.request(url, options).then((resp: http.HttpResponse): void => {
        probe.destroy();
        this.startStreamDownload(url, existing, resp);
        resolve();
      }).catch((e: BusinessError): void => {
        probe.destroy();
        reject(e);
      });
    });
  }

  private startStreamDownload(url: string, existing: number, probeResp: http.HttpResponse): void {
    const headers: Record<string, string> = probeResp.header as Record<string, string>;
    const code: number = probeResp.responseCode;
    let resume: boolean = false;
    let total: number = 0;

    if (code === 206) {
      resume = true;
      total = this.parseRangeTotal(this.headerValue(headers, 'content-range'));
    } else if (code === 416) {
      const total416: number = this.parseRangeTotal(this.headerValue(headers, 'content-range'));
      if (total416 > 0 && existing === total416) {
        // 断点文件已是完整压缩包，直接解压。
        this.extract();
        return;
      }
      resume = false; // 本地文件大小异常，重新完整下载。
    } else {
      resume = false;
      const len: string = this.headerValue(headers, 'content-length');
      total = len.length > 0 ? Number(len) : 0;
    }

    this.existingBytes = resume ? existing : 0;
    this.totalBytes = total;
    this.receivedBytes = 0;
    this.progressPct = this.totalBytes > 0 ?
      Math.min(99, Math.floor(this.existingBytes / this.totalBytes * 100)) : 0;
    this.lastUpdateMs = Date.now();
    this.lastReceivedBytes = 0;
    this.errorMsg = '';
    this.statusDetail = resume ? '从断点继续…' : '连接中…';
    this.resState = ResState.Downloading;
    this.setKeepScreenOn(true);

    try {
      if (resume) {
        // APPEND 标志本身不含写权限，必须与 READ_WRITE 组合，否则 writeSync 会以只读 fd 失败。
        this.zipFd = fs.openSync(this.zipPath,
          fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.APPEND).fd;
      } else {
        this.zipFd = fs.openSync(this.zipPath,
          fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC).fd;
      }
    } catch (e) {
      this.setError('无法创建临时文件');
      return;
    }

    this.httpClient = http.createHttp();
    // 会话 ID：防止已销毁连接的迟到回调污染新会话。
    const sessionId: number = ++this.session;
    this.httpClient.on('headersReceive', (header: Object) => {
      if (sessionId !== this.session) {
        return;
      }
      const h: Record<string, string> = header as Record<string, string>;
      const len: string = this.headerValue(h, 'content-length');
      if (len.length === 0) {
        return;
      }
      const lenNum: number = Number(len);
      if (resume && this.totalBytes > 0 && lenNum > this.totalBytes - this.existingBytes) {
        // 服务器忽略了 Range，返回了完整内容：继续追加会产生损坏文件。
        // 立即中止本会话，丢弃断点，全新下载。
        this.discardPartialAndRestart();
        return;
      }
      // 探测未拿到总大小时，从最终响应头补齐（206 时 content-length 为剩余大小）。
      if (this.totalBytes <= 0) {
        this.totalBytes = this.existingBytes + lenNum;
      }
    });
    this.httpClient.on('dataReceive', (data: ArrayBuffer) => {
      if (sessionId !== this.session) {
        return;
      }
      this.onChunk(data, sessionId);
    });
    this.httpClient.on('dataEnd', () => {
      if (sessionId !== this.session) {
        return;
      }
      this.onDownloadFinished(sessionId);
    });
    const streamOptions: http.HttpRequestOptions = { connectTimeout: 30000, readTimeout: 120000 };
    if (resume) {
      streamOptions.header = { 'Range': 'bytes=' + existing.toString() + '-' };
    }
    this.httpClient.requestInStream(url, streamOptions, (err: BusinessError, responseCode: number) => {
      if (sessionId !== this.session || this.resState !== ResState.Downloading) {
        return; // 已取消、已换会话或已进入解压流程
      }
      if (err) {
        this.handleDownloadError(err);
        return;
      }
      if (responseCode >= 400) {
        this.handleDownloadError(new Error('服务器返回 ' + responseCode) as BusinessError);
      }
      // 正常完成由 dataEnd 处理。
    });
  }

  // 断点续传失效（Range 被忽略等）：删除已损坏的断点文件，从头下载。
  private discardPartialAndRestart(): void {
    this.closeZipFile();
    this.cleanupHttp();
    this.attempt = 0;
    this.urlIndex = 0;
    try {
      fs.unlinkSync(this.zipPath);
    } catch (e) {
      // 文件可能已不存在
    }
    this.statusDetail = '检测到断点失效，重新完整下载…';
    this.retryNow();
  }

  private onChunk(data: ArrayBuffer, sessionId: number): void {
    if (this.resState !== ResState.Downloading || this.zipFd < 0 || sessionId !== this.session) {
      return;
    }
    try {
      fs.writeSync(this.zipFd, data);
    } catch (e) {
      this.setError('写入文件失败');
      return;
    }
    this.receivedBytes += data.byteLength;
    const done: number = this.existingBytes + this.receivedBytes;
    if (this.totalBytes > 0 && done > this.totalBytes + 1024 * 1024) {
      // 写入超过预期总量：响应内容与断点不匹配，丢弃重来。
      this.discardPartialAndRestart();
      return;
    }
    const now: number = Date.now();
    if (now - this.lastUpdateMs >= PROGRESS_UPDATE_INTERVAL_MS) {
      const elapsedMs: number = now - this.lastUpdateMs;
      const speed: number = (this.receivedBytes - this.lastReceivedBytes) * 1000 / elapsedMs;
      this.lastUpdateMs = now;
      this.lastReceivedBytes = this.receivedBytes;
      if (this.totalBytes > 0) {
        this.progressPct = Math.min(99, Math.floor(done / this.totalBytes * 100));
      }
      this.statusDetail = this.formatBytes(done) +
        (this.totalBytes > 0 ? ' / ' + this.formatBytes(this.totalBytes) : '') +
        ' · ' + this.formatBytes(speed) + '/s';
    }
  }

  private onDownloadFinished(sessionId: number): void {
    if (this.resState !== ResState.Downloading || sessionId !== this.session) {
      return;
    }
    this.closeZipFile();
    this.cleanupHttp();
    const done: number = this.existingBytes + this.receivedBytes;
    if (this.totalBytes > 0 && done < this.totalBytes) {
      // 会话提前结束，自动换源续传。
      this.handleDownloadError(new Error('连接中断') as BusinessError);
      return;
    }
    this.extract();
  }

  // 网络出错：轮换下载源并自动续传重试，超过上限才进入错误态（断点保留）。
  private handleDownloadError(e: BusinessError): void {
    this.closeZipFile();
    this.cleanupHttp();
    this.attempt++;
    if (this.attempt <= MAX_AUTO_RETRY) {
      this.urlIndex = (this.urlIndex + 1) % DOWNLOAD_URLS.length;
      this.statusDetail = '网络中断，自动换源重试 ' + this.attempt + '/' + MAX_AUTO_RETRY + '…';
      setTimeout((): void => {
        if (this.resState === ResState.Downloading) {
          this.retryNow();
        }
      }, 1500);
    } else {
      this.setKeepScreenOn(false);
      this.resState = ResState.Error;
      this.errorMsg = '下载多次中断：' + (e.message ? e.message : '网络错误') +
        '。已下载部分已保留，重试将从断点继续。';
      this.statusDetail = '';
    }
  }

  private cancelDownload(): void {
    this.closeZipFile();
    this.cleanupHttp();
    this.attempt = 0;
    try {
      fs.unlinkSync(this.zipPath);
    } catch (e) {
      // 文件可能尚未创建
    }
    this.resState = ResState.Missing;
    this.progressPct = 0;
    this.statusDetail = '已取消下载';
    this.setKeepScreenOn(false);
  }

  // ---------------------------------------------------------------------
  // extraction
  // ---------------------------------------------------------------------

  private extract(): void {
    this.resState = ResState.Extracting;
    this.statusDetail = '解压中…（约 1.7 GB，可能需要数分钟）';
    // 清理上次解压残留，保证每次都从压缩包完整解出。
    try {
      if (fs.accessSync(this.gameRoot)) {
        fs.rmdirSync(this.gameRoot);
      }
    } catch (e) {
      // 目录可能不存在
    }
    try {
      if (!fs.accessSync(this.gameRoot)) {
        fs.mkdirSync(this.gameRoot);
      }
    } catch (e) {
      this.setError('无法创建游戏目录');
      return;
    }
    zlib.decompressFile(this.zipPath, this.gameRoot).then((): void => {
      const gameDir: string = this.findGameDir();
      if (gameDir === '') {
        this.setError('解压完成但未找到游戏数据目录');
        return;
      }
      try {
        fs.unlinkSync(this.zipPath);
      } catch (e) {
        // 压缩包删除失败不影响使用
      }
      this.progressPct = 100;
      this.statusDetail = gameDir;
      this.resState = ResState.Ready;
      this.setKeepScreenOn(false);
    }).catch((e: BusinessError): void => {
      const msg: string = e.message ? e.message : '';
      if (e.code === 900003) {
        // ZIP 数据损坏：删除坏包与残留，重试将全新下载（避免 416→解压 死循环）。
        try {
          fs.unlinkSync(this.zipPath);
        } catch (e2) {
          // 文件可能已不存在
        }
        try {
          if (fs.accessSync(this.gameRoot)) {
            fs.rmdirSync(this.gameRoot);
          }
        } catch (e2) {
          // 目录可能不存在
        }
        this.setError('解压失败：压缩包数据损坏，已自动清理，请点击重试重新下载');
        return;
      }
      this.setError('解压失败：' + msg);
    });
  }

  private deleteResources(): void {
    try {
      if (fs.accessSync(this.gameRoot)) {
        fs.rmdirSync(this.gameRoot);
      }
    } catch (e) {
      this.setError('删除资源失败');
      return;
    }
    this.progressPct = 0;
    this.checkResources();
  }

  // ---------------------------------------------------------------------
  // helpers
  // ---------------------------------------------------------------------

  /**
   * 沉浸式：手机/平板上把状态栏与导航条藏掉，让游戏画面铺满整块屏（2in1 是窗口化的，保持不变）。
   *
   * 为什么要两处都调（EntryAbility.onWindowStageCreate + 这里）：真机上实测 onWindowStageCreate 里
   * getMainWindowSync() 那条链路有时拿不到"内容已加载完"的主窗口，调用会被静默忽略；页面里
   * getLastWindow() 拿到的一定是当前内容所在的窗口，时序最稳。两处都是幂等的。
   *
   * 为什么还要 setWindowSystemBarProperties：万一系统栏藏不掉（某些平板/PC 形态不允许），
   * 至少把白色系统栏换成游戏的暗色 + 金图标，不至于在画面上下露出两条白边。
   */
  private async applyImmersive(win: window.Window): Promise<void> {
    if (deviceInfo.deviceType === '2in1') {
      console.info('[ui] immersive skipped (2in1 keeps the window as it was)');
      return;
    }

    // 每一步单独 try/catch：某一步不支持（801/1300004）不能让后面的步骤被跳过。
    // 顺序按真机经验排：setWindowSystemBarEnable 在"非全屏/非最大化窗口"下不生效（SDK 文档明说），
    // 所以先试着用 API 11 的 setSpecificSystemBarEnabled 单独关掉状态栏，再用数组形式兜一层。
    try {
      await win.setWindowLayoutFullScreen(true);
      console.info('[ui] layoutFullScreen ok');
    } catch (e) {
      this.logImmersiveError('layoutFullScreen', e);
    }
    try {
      // 为什么还要开"沉浸式布局"：SceneBoard 的系统日志是
      //   SCBStatusBarView: isEnable changed: true, ... immersive is false
      // ——我们的 setSpecificSystemBarEnabled 明明 resolve 了，但系统 1.7 秒后又把状态栏打开，
      // 就是因为它认为这个窗口"不是沉浸式"。所以先把窗口的沉浸式标志立起来（API 12，只改布局/标志，
      // 不动窗口模式与尺寸），再关状态栏。
      win.setImmersiveModeEnabledState(true);
      console.info('[ui] immersive mode flag on');
    } catch (e) {
      this.logImmersiveError('immersiveModeState', e);
    }
    try {
      await win.setSpecificSystemBarEnabled('status', false, true);
      console.info('[ui] status bar hidden (specific)');
    } catch (e) {
      this.logImmersiveError('specific:status', e);
    }
    try {
      await win.setSpecificSystemBarEnabled('navigationIndicator', false, true);
      console.info('[ui] navigation indicator hidden (specific)');
    } catch (e) {
      this.logImmersiveError('specific:navigationIndicator', e);
    }
    try {
      await win.setWindowSystemBarEnable([]);
      console.info('[ui] system bars disabled (array form)');
    } catch (e) {
      this.logImmersiveError('systemBarEnable', e);
    }
    try {
      // 最后手段也是兜底：真藏不掉时把系统栏画成黑底金字，至少不是白条。
      await win.setWindowSystemBarProperties({
        statusBarColor: '#000000',
        navigationBarColor: '#000000',
        statusBarContentColor: '#e8c98a',
        navigationBarContentColor: '#e8c98a'
      });
      console.info('[ui] system bar colors set');
    } catch (e) {
      this.logImmersiveError('barProperties', e);
    }
    try {
      console.info('[ui] free window mode=' + win.isInFreeWindowMode());
    } catch (e) {
      this.logImmersiveError('isInFreeWindowMode', e);
    }
    // 真机现象：状态栏先被藏掉（SCBStatusBarView isEnable changed: false），约 1.7s 后系统又把它打开
    // （isEnable changed: true, immersive is false）。所以再补两次延时重设——如果系统只是窗口显示时
    // 恢复了一次，后续重设就能留住；如果它每次都恢复，说明这个窗口形态不允许（见 PLAN 15.4）。
    setTimeout(() => {
      this.hideSystemBarsAgain(win, 1);
    }, 1200);
    setTimeout(() => {
      this.hideSystemBarsAgain(win, 2);
    }, 3000);
    console.info('[ui] immersive done');
  }

  // 延时重设系统栏（只重设，不再动布局/沉浸式标志）
  private async hideSystemBarsAgain(win: window.Window, round: number): Promise<void> {
    try {
      await win.setSpecificSystemBarEnabled('status', false, true);
      console.info('[ui] status bar re-hidden round=' + round);
    } catch (e) {
      this.logImmersiveError('rehide:status:' + round, e);
    }
    try {
      // 底部那条白色手势条同样会被系统放回来（真机截图里有），一起重设
      await win.setSpecificSystemBarEnabled('navigationIndicator', false, true);
      console.info('[ui] navigation indicator re-hidden round=' + round);
    } catch (e) {
      this.logImmersiveError('rehide:nav:' + round, e);
    }
  }

  // 沉浸式每一步的错误码都单独打出来：801=不支持、1300004=无权限，其它是参数/状态问题。
  private logImmersiveError(step: string, error: Object): void {
    const e = error as BusinessError;
    console.error('[ui] immersive step ' + step + ' failed code=' + e.code + ' msg=' + e.message);
  }

  private setKeepScreenOn(on: boolean): void {
    if (this.mainWindow !== null) {
      try {
        this.mainWindow.setWindowKeepScreenOn(on).catch((): void => {
          // 设置失败不影响主流程
        });
      } catch (e) {
        // 窗口可能已销毁
      }
    }
  }

  private setError(msg: string): void {
    this.closeZipFile();
    this.cleanupHttp();
    this.setKeepScreenOn(false);
    this.resState = ResState.Error;
    this.errorMsg = msg;
    this.statusDetail = '';
  }

  private closeZipFile(): void {
    if (this.zipFd >= 0) {
      try {
        fs.closeSync(this.zipFd);
      } catch (e) {
        // fd 可能已失效
      }
      this.zipFd = -1;
    }
  }

  private cleanupHttp(): void {
    if (this.httpClient !== null) {
      try {
        this.httpClient.off('headersReceive');
        this.httpClient.off('dataReceive');
        this.httpClient.off('dataEnd');
        this.httpClient.destroy();
      } catch (e) {
        // 连接可能已断开
      }
      this.httpClient = null;
    }
  }

  // 响应头大小写不定，这里做常见两种形式的兜底查找。
  private headerValue(headers: Record<string, string>, name: string): string {
    const direct: string = headers[name];
    if (typeof direct === 'string' && direct.length > 0) {
      return direct;
    }
    const lower: string = headers[name.toLowerCase()];
    if (typeof lower === 'string' && lower.length > 0) {
      return lower;
    }
    const capitalized: string = headers[name.charAt(0).toUpperCase() + name.substring(1)];
    if (typeof capitalized === 'string') {
      return capitalized;
    }
    return '';
  }

  // "bytes 0-99/12345" → 12345；解析失败返回 0。
  private parseRangeTotal(rangeValue: string): number {
    const slash: number = rangeValue.lastIndexOf('/');
    if (slash < 0 || slash + 1 >= rangeValue.length) {
      return 0;
    }
    const total: number = Number(rangeValue.substring(slash + 1));
    return Number.isNaN(total) ? 0 : total;
  }

  private formatBytes(n: number): string {
    const gb: number = 1024 * 1024 * 1024;
    const mb: number = 1024 * 1024;
    if (n >= gb) {
      return (n / gb).toFixed(2) + ' GB';
    }
    if (n >= mb) {
      return (n / mb).toFixed(1) + ' MB';
    }
    return Math.round(n / 1024) + ' KB';
  }

  private stateLabel(): string {
    if (this.resState === ResState.Checking) {
      return '正在检测游戏资源…';
    }
    if (this.resState === ResState.Missing) {
      return '游戏资源未安装';
    }
    if (this.resState === ResState.Downloading) {
      return '正在下载游戏资源… ' + this.progressPct + '%';
    }
    if (this.resState === ResState.Extracting) {
      return '正在解压游戏资源…';
    }
    if (this.resState === ResState.Ready) {
      return '游戏资源已就绪';
    }
    if (this.resState === ResState.Error) {
      return '出错了';
    }
    return '';
  }

  // 原版标题界面美术（exe 里 RT_BITMAP #113..#118），由 rawfile 拷到 files 目录给 C++ 读。
  // 移植原则：这些是原版位图，不做任何重绘/改版式。
  private async ensureTitleAssets(): Promise<void> {
    const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
    const names: string[] = ['title_bg_113.bmp', 'title_btn_114.bmp', 'title_btn_115.bmp',
                             'title_btn_116.bmp', 'title_btn_117.bmp', 'title_btn_118.bmp'];
    for (const n of names) {
      try {
        const dst = ctx.filesDir + '/' + n;
        const data: Uint8Array = await ctx.resourceManager.getRawFileContent(n);
        let skip = false;
        try {
          const st = await fs.stat(dst);
          if (st.size === data.byteLength) {
            skip = true;
          }
        } catch (e) {
        }
        if (!skip) {
          const file = fs.openSync(dst, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE);
          fs.writeSync(file.fd, data.buffer);
          fs.closeSync(file);
          console.info('[title] ' + n + ' copied, ' + data.byteLength + ' bytes');
        }
      } catch (e) {
        console.error('[title] copy failed ' + n + ': ' + JSON.stringify(e));
      }
    }
  }

  // A3（OpenSWD3e）在 OHOS 上把 SDL_GetBasePath() 当资源根，那是 "assets://" 这种 rawfile URI，fopen 打不开；
  // 已打补丁让它改用 ProgramDirectory()+ "asset/"，也就是**应用级** filesDir（不是模块级 haps/entry/files）。
  // 所以这里必须用 getApplicationContext().filesDir，否则拷贝落在模块目录，A3 一个文件都找不到。
  private async ensureA3Assets(): Promise<void> {
    const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
    const root: string = ctx.getApplicationContext().filesDir + '/asset';
    const files: string[] = ['font.bin'];
    // swd3e.exe 的 RT_* 资源全量（make_resources.py 导出）：113..118 是启动器图，
    // 103.cur 光标、106/107/112.dlg 对话模板、119.wav 启动音等 —— 少了 .dlg 对话框就画不出来
    const launcher: string[] = ['103.cur', '106.dlg', '107.dlg', '112.dlg', '113.bmp', '114.bmp',
                               '115.bmp', '116.bmp', '117.bmp', '118.bmp', '119.wav', '120.wav',
                               '121.wav', '125.ico'];
    for (const n of launcher) {
      files.push('launcher/' + n);
    }
    let ok = 0;
    let fail = 0;
    for (const rel of files) {
      const dst = root + '/' + rel;
      try {
        const data: Uint8Array = await ctx.resourceManager.getRawFileContent('asset/' + rel);
        let size = -1;
        try {
          size = (await fs.stat(dst)).size;
        } catch (e) {
          size = -1;
        }
        if (size !== data.byteLength) {
          const slash = dst.lastIndexOf('/');
          try {
            await fs.mkdir(dst.substring(0, slash), true);
          } catch (e) {
            // 目录已存在
          }
          const file = fs.openSync(dst, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
          fs.writeSync(file.fd, data.buffer);
          fs.closeSync(file);
          console.info('[a3asset] ' + rel + ' copied ' + data.byteLength + ' bytes');
        }
        const after: number = (await fs.stat(dst)).size;
        if (after !== data.byteLength) {
          console.error('[a3asset] ' + rel + ' size ' + after + ' != ' + data.byteLength);
          fail++;
        } else {
          ok++;
        }
      } catch (e) {
        fail++;
        console.error('[a3asset] copy failed ' + rel + ': ' + JSON.stringify(e));
      }
    }
    console.info('[a3asset] done root=' + root + ' ok=' + ok + ' fail=' + fail);
  }

  // 把 rawfile 里的中文字模拷到应用 files 目录，供 C++ 引擎直接读
  private async ensureFontAsset(): Promise<void> {
    try {
      const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const dst = ctx.filesDir + '/npcfont_l8.bin';
      const data: Uint8Array = await ctx.resourceManager.getRawFileContent('npcfont_l8.bin');
      // 不能只判断「文件存在」：图集从 6144x288 扩到 6144x384（加了 907 个简体字），
      // 旧文件留着就会继续用旧图集，简体字显示空白。按字节数比对，不一致就覆盖。
      try {
        const st = await fs.stat(dst);
        if (st.size === data.byteLength) {
          return;
        }
        console.info('[font] size changed ' + st.size + ' -> ' + data.byteLength + ', recopy');
      } catch (e) {
        // 文件不存在，继续往下拷
      }
      const file = fs.openSync(dst, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE);
      fs.writeSync(file.fd, data.buffer);
      fs.closeSync(file);
      console.info('[font] npcfont_l8.bin copied, ' + data.byteLength + ' bytes');
    } catch (e) {
      console.error('[font] copy failed: ' + JSON.stringify(e));
    }
  }

  /** 引擎的帧率倍率：1× → 1.5× → 2× → 1×。 */
  // 必须是 @State：speedValueLabel() 要跟着重绘，否则点了按钮字不变（用户反馈过）。
  @State speedIndex: number = 0;
  private readonly speeds: Array<number> = [1.0, 1.5, 2.0];
  // 防抖：单击一次曾经连跳好几档（日志 200→100→150→200，帧间隔在 18/23/35ms 之间抖），
  // 500ms 内只认第一次点击；值没变就不写文件，免得引擎白读一次。
  private speedClickAt: number = 0;
  private speedWritten: number = -1;

  private speedValueLabel(): string {
    const value: number = this.speeds[this.speedIndex];
    return value === 1.0 ? '1×' : value + '×';
  }

  private cycleSpeed(): void {
    const now: number = Date.now();
    if (now - this.speedClickAt < 500) {
      console.info('[speed] debounced');
      return;
    }
    this.speedClickAt = now;
    this.speedIndex = (this.speedIndex + 1) % this.speeds.length;
    const value: number = this.speeds[this.speedIndex];
    if (value === this.speedWritten) {
      return;
    }
    try {
      const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const path: string = ctx.getApplicationContext().filesDir + '/.speed';
      const file = fs.openSync(path, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      fs.writeSync(file.fd, value.toFixed(1));
      fs.closeSync(file);
      this.speedWritten = value;
      console.info('[speed] request ' + value);
    } catch (e) {
      console.error('[speed] request failed: ' + JSON.stringify(e));
    }
  }

  /** 让引擎打开作弊界面（等价于桌面端的 Ctrl+F4）。引擎在应用级 files 目录里看这个标记文件。 */
  private requestCheatScreen(): void {
    try {
      const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const path: string = ctx.getApplicationContext().filesDir + '/.cheat_request';
      const file = fs.openSync(path, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      fs.closeSync(file);
      console.info('[cheat] request written ' + path);
    } catch (e) {
      console.error('[cheat] request failed: ' + JSON.stringify(e));
    }
  }

  private startGame(): void {
    this.engineStarted = true;
    this.inGame = true;
    // EntryAbility 的 onBackground 只有知道"游戏起来了"才注入 F8 暂停，所以这里登记一下
    ShellState.engineStarted = true;
    // 修改器的输入框会拉起软键盘。用 NONE：窗口尺寸不变，XComponent 不会重新协商 surface
    // （默认的 OFFSET 会把整个页面顶上去；任何窗口尺寸变化在鸿蒙上都可能让 SDL 的 swapchain 失效，
    //  上一轮踩过"黑屏有声"）。面板在上半屏，键盘盖住下半屏不影响输入。
    try {
      this.getUIContext().setKeyboardAvoidMode(KeyboardAvoidMode.NONE);
    } catch (e) {
      console.info('[ui] keyboard avoid mode not set: ' + JSON.stringify(e));
    }
    // 原版是 PC 游戏，没有息屏这回事；手机上玩的时候别让屏幕自己灭
    this.setKeepScreenOn(true);
    // 真机现象：从启动页切到游戏（建 XComponent）时，系统会把刚才藏掉的状态栏又放回来
    // （SCBStatusBarView isEnable changed: true）。所以进游戏后再补两次关闭。
    if (this.mainWindow !== null) {
      const win: window.Window = this.mainWindow;
      setTimeout(() => {
        this.hideSystemBarsAgain(win, 3);
      }, 1200);
      setTimeout(() => {
        this.hideSystemBarsAgain(win, 4);
      }, 2600);
    }
  }

  // ---------------------------------------------------------------------
  // UI
  // ---------------------------------------------------------------------

  // 单页面常驻 Surface：一旦进过游戏就再也不卸载 XComponent，
  // 否则重新 push Game 页会新建 Surface，而 SDL 鸿蒙后端不会重建 swapchain → 黑屏。
  @State engineStarted: boolean = false;
  @State inGame: boolean = false;
  // 虚拟手柄：触屏设备（手机/平板/折叠）默认显示，2in1（鸿蒙 PC）默认隐藏。
  @State padVisible: boolean = true;
  // 画面实测尺寸（vp）：手柄与浮层按它贴边摆，不写死分辨率
  @State viewW: number = 0;
  @State viewH: number = 0;
  // 右上角浮层：menuOpen 展开「⋯」菜单，trainerOpen 再展开修改器。
  // 浮层展开时手柄整体让位（见下面的条件）—— 手机上 871x405vp 的地方不够面板和方向盘并存，
  // 任务也要求"不要挡住虚拟手柄的按键区"。
  @State menuOpen: boolean = false;
  @State trainerOpen: boolean = false;
  // 轻提示：用自绘文字而不是 promptAction 弹窗 —— 弹窗会抢焦点，XComponent 失焦在鸿蒙上要重新协商
  // surface，代价比一行字大得多。
  @State toastMsg: string = '';
  private toastToken: number = 0;
  // 修改器的输入与"再点一次确认"状态
  @State goldText: string = '100000';
  @State levelText: string = '30';
  @State eventText: string = '';
  @State flagText: string = '';
  @State dangerLabel: string = '';
  private dangerUntil: number = 0;

  // Esc / 系统返回：只吞掉，什么都不做。
  //  - 绝不能让它关窗口：窗口一关 SDL 的 native window 就作废，再进来是新 Surface 配旧窗口 → 黑屏有声。
  //  - 也绝不能主动回启动页：引擎在游戏里用 Esc 关菜单/取消，ArkTS 同一时刻也收到返回，
  //    若在这里改 inGame 就会「关个菜单被踢回启动页」。return true 已足够阻断系统处理。
  // 回启动页只走「⋯ → 返回啟動頁」。
  onBackPress(): boolean {
    return true;
  }

  private showToast(msg: string): void {
    this.toastMsg = msg;
    const token: number = ++this.toastToken;
    setTimeout(() => {
      if (token === this.toastToken) {
        this.toastMsg = '';
      }
    }, 1800);
  }

  // 危险动作的"再点一次确认"：第一次点只把按钮换成确认态（5 秒内有效），第二次点才执行。
  // 为什么不用 AlertDialog：弹窗抢焦点会让 XComponent 失焦（鸿蒙上可能重建 surface），
  // 一个按钮两态既能防误触，又不打断游戏。
  private confirmTwice(action: string, run: () => void): void {
    const now: number = Date.now();
    if (this.dangerLabel === action && now < this.dangerUntil) {
      this.dangerLabel = '';
      this.dangerUntil = 0;
      run();
      return;
    }
    this.dangerLabel = action;
    this.dangerUntil = now + 5000;
    this.showToast('再點一次確認：' + action);
    setTimeout(() => {
      if (this.dangerLabel === action) {
        this.dangerLabel = '';
      }
    }, 5000);
  }

  /**
   * 修改器：把命令写进应用级 files 目录的 .cheat_cmd，引擎（SDL 线程）每 250ms 读一次、执行后删除该文件。
   * 为什么走文件而不走 napi：这条桥已经存在（.speed / .cheat_request 同一套），引擎侧不用为每条命令
   * 各开一个导出符号；250ms 的延迟对改钱、改等级这类操作完全够用。
   */
  private sendCheat(command: string): void {
    try {
      const ctx = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const path: string = ctx.getApplicationContext().filesDir + '/.cheat_cmd';
      const file = fs.openSync(path, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      fs.writeSync(file.fd, command + '\n');
      fs.closeSync(file);
      console.info('[trainer] -> ' + command);
      this.showToast('已執行：' + command);
    } catch (e) {
      console.error('[trainer] write failed: ' + JSON.stringify(e));
      this.showToast('寫入失敗（見 hilog）');
    }
  }

  private goldValue(): number {
    const value: number = Number.parseInt(this.goldText, 10);
    return Number.isNaN(value) ? -1 : value;
  }

  private levelValue(): number {
    const value: number = Number.parseInt(this.levelText, 10);
    return Number.isNaN(value) ? -1 : value;
  }

  private eventValue(): number {
    const value: number = Number.parseInt(this.eventText, 10);
    return Number.isNaN(value) ? -1 : value;
  }

  private flagValue(): number {
    const value: number = Number.parseInt(this.flagText, 10);
    return Number.isNaN(value) ? -1 : value;
  }

  // ---- 右上角「⋯」菜单 -----------------------------------------------------
  // 之前四个胶囊（手柄/加速/除錯/返回）平铺在画面右上角，既挤在 dpad 上方、又和美术不搭；
  // 现在只留一个「⋯」，点开才是竖排菜单，条目样式跟游戏内菜单一致。
  @Builder
  TopMenuPanel() {
    Column() {
      Row() {
        Text('手柄').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
        Text(this.padVisible ? '開' : '關').fontSize(12).fontColor('#c9bda6').fontFamily(SERIF)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        this.padVisible = !this.padVisible;
        console.info('[pad] visible=' + this.padVisible);
      })

      Divider().color(GOLD_FAINT).strokeWidth(1)

      Row() {
        Text('加速').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
        Text(this.speedValueLabel()).fontSize(12).fontColor('#c9bda6').fontFamily(SERIF)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        this.cycleSpeed();
      })

      Divider().color(GOLD_FAINT).strokeWidth(1)

      Row() {
        Text('修改器').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
        Text('›').fontSize(16).fontColor('#c9bda6').fontFamily(SERIF)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        this.menuOpen = false;
        this.trainerOpen = true;
      })

      Divider().color(GOLD_FAINT).strokeWidth(1)

      Row() {
        Text('除錯').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
        Text('Ctrl+F4').fontSize(11).fontColor('#6f685e').fontFamily(SERIF)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        this.requestCheatScreen();
        this.showToast('已請求除錯畫面');
      })

      Divider().color(GOLD_FAINT).strokeWidth(1)

      // 手动修复声音：和 onForeground 的自动恢复走同一条链路（vkey.resumeAudio → 引擎 A3OHOS_ReopenAudio）。
      // 为什么留这个入口：除了"切后台回来"，音频焦点被别的应用抢走时也会没声音，那时没有生命周期回调可用。
      Row() {
        Text('修復聲音').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
        Text('恢復').fontSize(12).fontColor('#c9bda6').fontFamily(SERIF)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        let resumed: boolean = false;
        try {
          resumed = vkey.resumeAudio();
        } catch (e) {
          resumed = false;
        }
        console.info('[pad] manual audio resume=' + resumed);
        this.showToast(resumed ? '聲音已恢復' : '沒有可恢復的音訊裝置');
        this.menuOpen = false;
      })

      Divider().color(GOLD_FAINT).strokeWidth(1)

      Row() {
        Text('返回啟動頁').fontSize(15).fontColor(GOLD).fontFamily(SERIF).layoutWeight(1)
      }
      .width('100%').height(42).padding({ left: 14, right: 14 })
      .onClick(() => {
        this.menuOpen = false;
        this.trainerOpen = false;
        this.inGame = false;
      })
    }
    .width(196)
    .padding({ top: 4, bottom: 4 })
    .backgroundColor(PAD_FILL_DEEP)
    .border({ width: 1.2, color: GOLD_LINE })
    .borderRadius(12)
    .position({ x: this.viewW - 20 - 196, y: 64 })
    .onClick(() => {
      // 面板自己吃掉点击：否则点条目会同时落到下面的"点空白收起"层
    })
  }

  // ---- 修改器面板 ---------------------------------------------------------
  // 写文件的命令语法见 work/OpenSWD3e/src/game/game.cpp 的 ApplyTrainer：
  //   gold N / heal / exp N / level N / stat N / flag N 0|1 / event N
  // 面板 460vp 宽、贴顶摆，手柄在它打开时让位，键盘（NONE 模式）从底部盖上来也不会压到输入框。
  @Builder
  TrainerPanel() {
    Column({ space: 8 }) {
      Row() {
        Text('修改器').fontSize(17).fontColor(GOLD_BRIGHT).fontFamily(SERIF).fontWeight(FontWeight.Medium)
          .layoutWeight(1)
        Text('關閉').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF)
          .padding({ left: 12, right: 2, top: 4, bottom: 4 })
          .onClick(() => {
            this.trainerOpen = false;
          })
      }
      .width('100%').height(26)

      Divider().color(GOLD_FAINT).strokeWidth(1)

      // 金錢：三個常用額度 + 任意金額（引擎的 gold 是"設定"不是累加，所以這裡明說）
      Row({ space: 8 }) {
        Text('金錢').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF).width(44)
        Text('1 萬')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('gold 10000'); })
        Text('10 萬')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('gold 100000'); })
        Text('100 萬')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('gold 1000000'); })
        TextInput({ text: this.goldText, placeholder: '金額' })
          .type(InputType.Number).fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .placeholderColor('#8a7f6e')
          .height(32).width(112).padding({ left: 8, right: 8 })
          .backgroundColor('#66000000').border({ width: 1, color: GOLD_LINE }).borderRadius(6)
          .onChange((value: string) => { this.goldText = value; })
        Text('設定')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => {
            const value: number = this.goldValue();
            if (value < 0) {
              this.showToast('金額要是數字');
              return;
            }
            this.sendCheat('gold ' + value);
          })
      }
      .width('100%')

      // 角色：一开始常用的三条（满血 / 属性 / 经验）
      Row({ space: 8 }) {
        Text('角色').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF).width(44)
        Text('滿血')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('heal'); })
        Text('屬性 200')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('stat 200'); })
        Text('經驗 10 萬')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => { this.sendCheat('exp 100000'); })
      }
      .width('100%')

      // 等级单独一行：改等级会让成长曲线对不上存档，属于危险项（要连点两次）
      Row({ space: 8 }) {
        Text('等級').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF).width(44)
        TextInput({ text: this.levelText, placeholder: '1-99' })
          .type(InputType.Number).fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .placeholderColor('#8a7f6e')
          .height(32).width(76).padding({ left: 8, right: 8 })
          .backgroundColor('#66000000').border({ width: 1, color: GOLD_LINE }).borderRadius(6)
          .onChange((value: string) => { this.levelText = value; })
        Text(this.dangerLabel === '改等級' ? '再點確認' : '套用（全員）')
          .fontSize(13)
          .fontColor(this.dangerLabel === '改等級' ? INK : GOLD)
          .fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(this.dangerLabel === '改等級' ? '#d9e8c98a' : PAD_FILL)
          .border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => {
            const value: number = this.levelValue();
            if (value < 1 || value > 99) {
              this.showToast('等級要 1~99');
              return;
            }
            this.confirmTwice('改等級', () => {
              this.sendCheat('level ' + value);
            });
          })
        Text('1~99，全員').fontSize(11).fontColor('#6f685e').fontFamily(SERIF)
      }
      .width('100%')

      Divider().color(GOLD_FAINT).strokeWidth(1)

      // 劇情：跳事件（危险，二次确认）与旗标开关
      Row({ space: 8 }) {
        Text('劇情').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF).width(44)
        TextInput({ text: this.eventText, placeholder: '事件 id' })
          .type(InputType.Number).fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .placeholderColor('#8a7f6e')
          .height(32).width(120).padding({ left: 8, right: 8 })
          .backgroundColor('#66000000').border({ width: 1, color: GOLD_LINE }).borderRadius(6)
          .onChange((value: string) => { this.eventText = value; })
        Text(this.dangerLabel === '跳事件' ? '再點確認' : '跳轉')
          .fontSize(13)
          .fontColor(this.dangerLabel === '跳事件' ? INK : GOLD)
          .fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(this.dangerLabel === '跳事件' ? '#d9e8c98a' : PAD_FILL)
          .border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => {
            const value: number = this.eventValue();
            if (value <= 0) {
              this.showToast('事件 id 要是正整數');
              return;
            }
            this.confirmTwice('跳事件', () => {
              this.sendCheat('event ' + value);
            });
          })
      }
      .width('100%')

      Row({ space: 8 }) {
        Text('旗標').fontSize(13).fontColor('#c9bda6').fontFamily(SERIF).width(44)
        TextInput({ text: this.flagText, placeholder: '旗標 id' })
          .type(InputType.Number).fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .placeholderColor('#8a7f6e')
          .height(32).width(120).padding({ left: 8, right: 8 })
          .backgroundColor('#66000000').border({ width: 1, color: GOLD_LINE }).borderRadius(6)
          .onChange((value: string) => { this.flagText = value; })
        Text('置位')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => {
            const value: number = this.flagValue();
            if (value < 0) {
              this.showToast('旗標要是數字');
              return;
            }
            this.sendCheat('flag ' + value + ' 1');
          })
        Text('清除')
          .fontSize(13).fontColor(GOLD).fontFamily(SERIF)
          .padding({ left: 12, right: 12, top: 6, bottom: 6 })
          .backgroundColor(PAD_FILL).border({ width: 1, color: GOLD_LINE }).borderRadius(7)
          .onClick(() => {
            const value: number = this.flagValue();
            if (value < 0) {
              this.showToast('旗標要是數字');
              return;
            }
            this.sendCheat('flag ' + value + ' 0');
          })
      }
      .width('100%')

      Text('金錢是「直接設定」不是累加；跳事件與改等級要連點兩次確認。指令寫進 files/.cheat_cmd，引擎每 250ms 讀一次。')
        .fontSize(10).fontColor('#6f685e').fontFamily(SERIF).width('100%')
    }
    .width(540)
    .padding({ left: 16, right: 16, top: 12, bottom: 12 })
    .backgroundColor(PAD_FILL_DEEP)
    .border({ width: 1.2, color: GOLD_LINE })
    .borderRadius(14)
    .position({ x: (this.viewW - 540) / 2, y: 10 })
    .onClick(() => {
      // 吃掉面板上的点击，不要传到下面的"点空白收起"层
    })
  }

  @Builder
  Toast() {
    Text(this.toastMsg)
      .fontSize(14)
      .fontColor(GOLD_BRIGHT)
      .fontFamily(SERIF)
      .textAlign(TextAlign.Center)
      .maxLines(2)
      .width(320)
      .padding({ left: 14, right: 14, top: 8, bottom: 8 })
      .backgroundColor(PAD_FILL_DEEP)
      .border({ width: 1, color: GOLD_LINE })
      .borderRadius(9)
      // 浮层打开时把提示挪到下方：否则它会盖住修改器面板的标题行（真机截图里出现过）
      .position({ x: (this.viewW - 320) / 2, y: (this.menuOpen || this.trainerOpen) ? this.viewH - 66 : 16 })
  }

  @Builder
  GameSurface() {
    Stack({ alignContent: Alignment.TopStart }) {
      Row() {
        XComponent({ id: 'SDL_XComponent', type: XComponentType.SURFACE, libraryname: 'SDL3' })
          .id('SDL_XComponent')
          .focusable(true)
          .defaultFocus(true)
          .focusOnTouch(true)
      }
      .width('100%')
      .height('100%')

      // 点空白处收起浮层。这一层只在菜单打开时才存在，平时不存在，所以不会挡住游戏内的触摸。
      if (this.menuOpen || this.trainerOpen) {
        Column()
          .width('100%')
          .height('100%')
          .backgroundColor('#01000000')
          .onClick(() => {
            this.menuOpen = false;
            this.trainerOpen = false;
          })
      }

      // 右上角唯一入口：一个「⋯」。原来平铺的四个胶囊全收进这里，画面右上角只剩一个 44vp 的圆。
      Stack() {
        Text('⋯')
          .fontSize(22)
          .fontColor(GOLD)
          .fontFamily(SERIF)
          .fontWeight(FontWeight.Bold)
      }
      .width(44)
      .height(44)
      .borderRadius(22)
      .backgroundColor(this.menuOpen ? '#cc1a1206' : PAD_FILL)
      .border({ width: 1.4, color: GOLD_LINE })
      .position({ x: this.viewW - 20 - 44, y: 14 })
      .focusable(false)
      .onClick(() => {
        this.menuOpen = !this.menuOpen;
        if (!this.menuOpen) {
          this.trainerOpen = false;
        }
      })

      if (this.menuOpen) {
        this.TopMenuPanel()
      }
      if (this.trainerOpen) {
        this.TrainerPanel()
      }

      if (this.toastMsg !== '') {
        this.Toast()
      }

      // ---- 虚拟手柄 -------------------------------------------------------
      // 每个键都单独定位（position），不套一层铺满屏幕的容器：
      // 铺满的透明层会把触摸全部吃掉，XComponent 就再也收不到游戏内的点击了。
      // 浮层（菜单/修改器）打开时整块让位，面板不会压住按键。
      if (this.padVisible && !this.menuOpen && !this.trainerOpen && this.viewW > 320 && this.viewH > 240) {
        DirectionWheel({ diameter: this.viewH < 380 ? 150 : 168 })
          .position({ x: 22, y: this.viewH - 22 - (this.viewH < 380 ? 150 : 168) })

        // 右侧一列动作键：離屏幕右缘 22vp（避开系统手势的返回热区），竖排和游戏菜单同一种排版。
        // 「選單」也发 Enter：A3 里 Enter 就是开菜单，战斗里 Enter 的按下还会被 battle_turn_input.cpp
        // 复制成 Space（GameKeys::confirm），一键通吃。
        ActionKey({ label: '選單', scancode: SCAN_ENTER, diameter: 62 })
          .position({ x: this.viewW - 22 - 62, y: this.viewH - 22 - 82 - 14 - 64 - 14 - 62 })
        ActionKey({ label: '取消', scancode: SCAN_ESCAPE, diameter: 64 })
          .position({ x: this.viewW - 22 - 64, y: this.viewH - 22 - 82 - 14 - 64 })
        ActionKey({ label: '確認', scancode: SCAN_ENTER, diameter: 82, primary: true })
          .position({ x: this.viewW - 22 - 82, y: this.viewH - 22 - 82 })
      }
    }
    .width('100%')
    .height('100%')
    // 不用 expandSafeArea：setWindowLayoutFullScreen(true) 已经把页面铺到整块屏，
    // 再 expand 一次会让这个 Stack 比 XComponent 高出一截（真机实测多出 98px，手柄因此被切到屏幕外）。
    .onAreaChange((oldValue: Area, newValue: Area) => {
      // 手柄要贴着真实可用区的边（沉浸式下就是整块屏），所以用画面的实测尺寸算位置，不写死分辨率。
      this.viewW = Number(newValue.width);
      this.viewH = Number(newValue.height);
      if (this.viewW === 0 || this.viewH === 0) {
        console.info('[pad] area still zero: ' + this.viewW + 'x' + this.viewH);
      }
    })
  }

  build() {
    Stack() {
      if (this.engineStarted) {
        this.GameSurface()
      }
      if (!this.inGame) {
        this.StartPage()
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#171310')
  }

  // 启动页：标题 + 资源状态 + 主按钮。
  // 手机上原来的版式在 21:9 横屏里超出可用区（底部按钮被系统导航条盖住、点不到，真机复现过），
  // 所以把间距收紧、标题字号收到 30、按钮 48，并把内容整体垂直居中 —— 沉浸式之后 405vp 的高度里放得下。
  @Builder
  StartPage() {
    Column() {
      Column({ space: 6 }) {
        Text('轩辕剑叁外传·天之痕')
          .fontSize(30)
          .fontWeight(FontWeight.Bold)
          .fontColor(GOLD)
          .fontFamily(SERIF)
        Text('自研 C++ / SDL3 引擎 · HarmonyOS 移植')
          .fontSize(14)
          .fontColor('#9a9186')
          .fontFamily(SERIF)
      }
      .margin({ top: 16 })

      Column({ space: 8 }) {
        Text(this.stateLabel())
          .fontSize(17)
          .fontWeight(FontWeight.Medium)
          .fontColor('#e0dcd4')
          .fontFamily(SERIF)

        if (this.resState === ResState.Downloading) {
          Progress({ value: this.progressPct, total: 100, type: ProgressType.Linear })
            .width('100%')
            .height(8)
            .color(GOLD)
        }
        if (this.resState === ResState.Extracting) {
          LoadingProgress()
            .width(36)
            .height(36)
            .color(GOLD)
        }
        if (this.statusDetail !== '' && this.resState !== ResState.Error) {
          Text(this.statusDetail)
            .fontSize(12)
            .fontColor('#9a9186')
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        if (this.resState === ResState.Error && this.errorMsg !== '') {
          Text(this.errorMsg)
            .fontSize(13)
            .fontColor('#e07060')
            .maxLines(3)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
      }
      .width('76%')
      .padding(18)
      .margin({ top: 18 })
      .borderRadius(14)
      .backgroundColor('#2a251d')
      .border({ width: 1, color: '#33e8c98a' })
      .alignItems(HorizontalAlign.Center)

      Row({ space: 16 }) {
        if (this.resState === ResState.Ready) {
          Button('开始游戏')
            .width(168)
            .height(48)
            .fontSize(18)
            .fontFamily(SERIF)
            .fontColor(GOLD_BRIGHT)
            .backgroundColor('#8a6d3b')
            .border({ width: 1, color: GOLD })
            .borderRadius(10)
            .onClick(() => {
              this.startGame();
            })
          Button('删除资源')
            .width(112)
            .height(48)
            .fontSize(15)
            .fontFamily(SERIF)
            .backgroundColor('#4a3f2f')
            .fontColor('#c9bda6')
            .borderRadius(10)
            .onClick(() => {
              this.deleteResources();
            })
        }
        if (this.resState === ResState.Missing) {
          Button('下载游戏资源（1.4 GB）')
            .height(48)
            .fontSize(16)
            .fontFamily(SERIF)
            .backgroundColor('#8a6d3b')
            .fontColor(GOLD_BRIGHT)
            .borderRadius(10)
            .onClick(() => {
              this.beginDownload();
            })
        }
        if (this.resState === ResState.Downloading) {
          Button('取消下载')
            .height(48)
            .fontSize(16)
            .fontFamily(SERIF)
            .backgroundColor('#4a3f2f')
            .fontColor('#c9bda6')
            .borderRadius(10)
            .onClick(() => {
              this.cancelDownload();
            })
        }
        if (this.resState === ResState.Error) {
          Button('重试下载')
            .height(48)
            .fontSize(16)
            .fontFamily(SERIF)
            .backgroundColor('#8a6d3b')
            .fontColor(GOLD_BRIGHT)
            .borderRadius(10)
            .onClick(() => {
              this.beginDownload();
            })
        }
      }
      .margin({ top: 20 })

      Blank()

      Column({ space: 2 }) {
        Text('游戏数据：github.com/kunruiw1991/tianzhihen-online（下载 1.4 GB，安装后约 3.2 GB）')
          .fontSize(10)
          .fontColor('#6f685e')
        Text('文件格式参考：Reonowo/swd3e-utils · 上游游戏：大宇资讯《轩辕剑叁外传：天之痕》2.03')
          .fontSize(10)
          .fontColor('#6f685e')
      }
      .margin({ bottom: 10 })
    }
    .width('100%')
    .height('100%')
    .padding({ top: 8, bottom: 8 })
    .backgroundColor('#171310')
    .alignItems(HorizontalAlign.Center)
  }
}
