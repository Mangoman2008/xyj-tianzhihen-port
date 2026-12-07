// Title.gen.h.proposal —— 《轩辕剑叁外传·天之痕》启动标题 / 开始界面
//
// 证据、坐标来源与复跑方式见同目录：
//   TitleSpec.md  —— 完整规格（按钮/坐标/动作/美术/冲突纠正）
//   REPORT.md     —— 结论 + 证据地址 + UNKNOWN
//   verify_title.py —— 58 项断言，全过才 exit 0
//   title_evidence.json / title_bg_113.png / title_btn_114..118.png
//
// 重要：本文件的坐标不是估算，是 swd3e.exe 的 sub_428210(WM_INITDIALOG) 里
//       SetWindowPos 立即数（0x4282A9..0x428342）；按钮文字是 RT_BITMAP #114..#118
//       上画死的图，不是字符串资源。改动前请先看 verify_title.py 是否仍全过。
//
// 版本说明：坐标/文字来自 2.03 版 swd3e.exe（PE 时间戳 2000-12-22）。
//           all_sys.tsw 里另有一套「起承轉結」四选项标题美术（seq 26/32），
//           未被该 exe 的 0x6B 对话框引用，见文件末尾的 kTitleAltButtons。

#pragma once

// action 取值（在需求给的 0/1/2/3 基础上扩了两个，因为本作标题页确实有"开网页/开说明"）：
//   0 = new        新游戏（開始遊戲）
//   1 = continue   继续/读取进度（讀取進度：扫描并存取最新存档，见 REPORT.md §5）
//   2 = settings   设置（本版本标题页没有；保留给 seq 32 那套「轉」）
//   3 = quit       退出（離開）
//   4 = homepage   打开官网（連絡網站，www.softstar.com.tw）
//   5 = readme     打开说明文件（說明文，Readme.txt）
enum TitleAction {
  kTitleActionNew = 0,
  kTitleActionContinue = 1,
  kTitleActionSettings = 2,
  kTitleActionQuit = 3,
  kTitleActionHomepage = 4,
  kTitleActionReadme = 5,
};

typedef struct TitleButton {
  const char* textTrad;  // 按钮原文（繁体）——注意：原文是位图上的字，这里只是转写
  const char* textHans;  // 简体转写，供简中 UI 用
  int action;
  int x, y, w, h;        // 屏幕像素坐标（640x480），实测，非估算
  int iconSeq;           // all_sys.tsw 记录号；-1 = 该按钮不用 tsw（本作走 exe 内位图）
} TitleButton;

// 屏幕布局（640x480，两列两行 + 底部居中）：
//
//   [讀取進度]            [連絡網站]        y=320..360
//   (184,320)             (352,320)
//
//   [開始遊戲]            [說明文]          y=360..400
//   (184,360)             (352,360)
//
//                 [離開]                    y=416..456
//                 (272,416)
//
// 对应控件 ID：1038 / 1039 / 1040 / 1041 / 1042（RT_DIALOG #0x6B 的 5 个 STATIC）
static const TitleButton kTitleButtons[] = {
    {"讀取進度", "读取进度", kTitleActionContinue, 184, 320, 112, 40, -1},  // 1038 / bmp #114
    {"開始遊戲", "开始游戏", kTitleActionNew,      184, 360, 112, 40, -1},  // 1039 / bmp #115
    {"連絡網站", "连络网站", kTitleActionHomepage, 352, 320, 112, 40, -1},  // 1040 / bmp #116
    {"說明文",   "说明文",   kTitleActionReadme,   352, 360, 112, 40, -1},  // 1041 / bmp #117
    {"離開",     "离开",     kTitleActionQuit,     272, 416, 112, 40, -1},  // 1042 / bmp #118
};
static const int kTitleButtonCount = 5;

// 控件 ID（调试/自动化点击用；与上表同序）
static const int kTitleButtonCtrlId[] = {1038, 1039, 1040, 1041, 1042};

// 美术：本作标题实际使用的 exe 内位图（RT_BITMAP，8bpp）
static const int kTitleBgBmpId = 113;                                // 640x480，含 logo/版权/5 行浅色字
static const int kTitleButtonBmpId[] = {114, 115, 116, 117, 118};    // 112x40，悬停高亮态

// 对话框本身
static const int kTitleDialogId = 0x6B;        // RT_DIALOG #107
static const int kTitleDlgProc = 0x428210;     // sub_428210
static const int kTitleBgCtrlId = 1029;        // 整屏背景 STATIC，SetWindowPos → 0,0,640,480

// all_sys.tsw 里的另一套标题美术（“起承轉結”版；本 exe 的 0x6B 未引用）
// 归属 UNKNOWN：早期设计残留 / 移动版 / HD 版沿用，均有旁证但无法定论（见 REPORT.md U1）
static const int kTitleBgSeq = 26;          // m_底圖_啟動選單01  640x480  offset 5196268  size 408265
static const int kTitleOptionGlowSeq = 32;  // m_根選單選項       80x64 x4  offset 5604533  size 31352
static const int kTitleDemoMarkSeq = 133;   // m_試玩版圖         160x32    offset 6098638  size 7597

// 备用方案：如果目标版本要复刻「起承轉結」那套四选项标题（外部资料一致：
// 起=新游戏、承=读取进度、轉=游戏设定、結=离开游戏）。
// 只有 sprite 尺寸（80x64）与背景上的字心位置是实测；可点击矩形没有证据 → 全部 -1（布局待定）。
typedef struct TitleAltButton {
  const char* glyphTrad;  // 背景图上烤死的单字
  const char* glyphHans;
  int action;
  int glowFrame;          // seq 32 的帧号
  int x, y, w, h;         // -1 = 布局待定（不要填像素）
} TitleAltButton;

static const TitleAltButton kTitleAltButtons[] = {
    {"起", "起", kTitleActionNew,      0, -1, -1, 80, 64},
    {"承", "承", kTitleActionContinue, 1, -1, -1, 80, 64},
    {"轉", "转", kTitleActionSettings, 2, -1, -1, 80, 64},
    {"結", "结", kTitleActionQuit,     3, -1, -1, 80, 64},
};
static const int kTitleAltButtonCount = 4;

// 实测参考（仅注释，别当布局常量用）：
//   背景 0026 上四个字的暗像素包围盒 x 约 143..170 / 256..281 / 365..389 / 468..488，
//   y 约 325..360；字距约 108 px。80x64 高亮框应以此为中心叠放。
