#include "MapScene.h"

#include "FontAtlas.h"
#include "GameDir.h"
#include "MapLinks.gen.h"
#include "MapMusic.gen.h"   // 528 条地图 BGM + 109 条名表（属主 bgmfix_probe/gen_mapmusic.py）
#include "MapTheme.gen.h"
#include "MapGrid.gen.h"
#include "MapNpcs.gen.h"
#include "MapPlacements.gen.h"
#include "BattleSprites.gen.h"
#include "ItemCatalog.gen.h"
#include "MonStats.gen.h"
#include "Bestiary.gen.h"     // 神魔異事錄（159 条），属主 tools/gen_bestiary.py
#include "Alchemy.gen.h"      // 煉化配方（373 条），属主 tools/gen_alchemy.py
#include "Ghost.gen.h"        // 符鬼（五系/奇術表/餵食表），属主 tools/gen_ghost.py
#include "MonPortrait.gen.h"  // 图鉴立绘（all_char.tsw 59 号槽），属主 tools/gen_portraits.py
#include "SaveV5.h"           // 存档 v5
#include "StoryVm.h"          // 剧情脚本 VM（talk1-4.dat）
#include "Title.gen.h"
#include "TitleArt.gen.h"   // 内嵌原版标题位图（RGB565）
#include "QiTitle.gen.h"     // 「啟承轉結」启动界面（seq26 背景 + seq32 四帧）        // 原版标题界面 5 按钮（title_probe 从 exe 的 RT_DIALOG 0x6B 解出）（8192 位旗标/64 变量/4 人/背包/符鬼）
#include "NpcFont.gen.h"
#include "NpcTalk.gen.h"
#include "NpcTalkHans.gen.h"
#include "Big5Map.gen.h"    // Big5 → UTF-8（VM 的 Talk 文本），属主 tools/data/stats/dialog_text_probe
#include "MapChunkIndex.gen.h"
#include "Lzo.h"
#include "MagicArt.gen.h"   // spellId -> all_magic.tsw seq（D03 法术动画）
#include "MapGotos.gen.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace tzh {
namespace {

constexpr float kMapScale = 2.0f;         // map rendered at 2x into the 1280x720 logical view
constexpr float kRunMul = 1.7f;            // R 键跑步倍率（原版：R 切换跑步/走路）

// ---------------------------------------------------------------------------
// D15 踩地雷：原版 ChanceOfBattle(step,1) @0x0cbe40 是「每走 1 格掷一次骰」，
// 每图有 4 段 (区段跨度, 遇敌率)，命中后再按遇敌区矩形挑 sceneId。
// 那份数据在 .bss（*(0x107e04) / *(0x129d80)），运行时才由加载器填，**没有解出**。
// 所以下面两个是工程参数，不是原版真值：
//   kEncounterChancePercent = 5  → 平均 20 格一战（P0-8 计划里「默认 1/20 步」）
//   kEncounterMinSteps      = 3  → 战斗结束后的保护步数（防刚打完又立刻踩到）
// UNKNOWN：每图真实遇敌率、区段跨度、遇敌区矩形。解出后替换这里即可。
// ---------------------------------------------------------------------------
constexpr int kEncounterChancePercent = 5;
constexpr int kEncounterMinSteps = 3;
constexpr int kViewW = 1280;
constexpr int kViewH = 720;
constexpr float kWalkSpeed = 90.0f;       // map pixels per second
constexpr uint32_t kAnimFrameMs = 100;    // walk animation frame duration
constexpr size_t kWalkFrames = 8;
constexpr float kTouchDeadzone = 18.0f;   // logical px before movement starts
constexpr float kTouchFullSpeed = 80.0f;  // logical px drag for full speed
constexpr float kGridToMap = 8.0f;        // 1 grid (16px in chunk space) -> 8 map px (TSW = chunk/2)
constexpr float kFadeMs = 320.0f;         // scene transition fade duration
constexpr float kTopMargin = 8.0f;        // feet may reach y=8 so exits on the top edge stay reachable
// 原版 cAstarPathfinder::NormalCondition 的不可走掩码 = bit30 | bit23 = 0x40800000
// （见 tools/data/stats/collision_probe/walkability.md §3.1）。本数据 463 张图 2,006,797 格里
// bit23 一次都没出现，所以和 0x40000000 等价；但语义必须对齐原版，别再写 0x60000000（那会多算 bit29）。
constexpr uint32_t kSolidMask = 0x40800000u;
// 单帧位移上限 = 1 格（16px）：低帧率/跑步时把一帧位移切成多段逐段判定，防止一步跨过一格墙。
constexpr float kMaxCollisionStep = 16.0f;
// 斜向一步的「两侧正交格」检查：8 邻域只允许在两边都能走时斜着走（原版 TakeNoncrossRing 禁切角）。
constexpr float kCollisionEps = 0.001f;
// 玩家属性不再用占位基准：从 level.dat 的升级表取（见 ApplyLevelStats），装备加成另叠。

// Unit movement vector per direction (map coordinates, y grows downward).
void DirVector(int dir, float* dx, float* dy) {
  static const float kDx[MAPDIR_COUNT] = {0.0f, 0.0f, 1.0f, -1.0f, 0.7071f, 0.7071f, -0.7071f, -0.7071f};
  static const float kDy[MAPDIR_COUNT] = {1.0f, -1.0f, 0.0f, 0.0f, 0.7071f, -0.7071f, -0.7071f, 0.7071f};
  *dx = kDx[dir];
  *dy = kDy[dir];
}

// Quantize a (dx, dy) vector to one of the 8 directions.
int QuantizeDir(float dx, float dy) {
  const float ax = std::fabs(dx);
  const float ay = std::fabs(dy);
  constexpr float kTan = 2.4142f;  // tan(67.5deg)
  if (ax > ay * kTan) {
    return dx > 0 ? MAPDIR_E : MAPDIR_W;
  }
  if (ay > ax * kTan) {
    return dy > 0 ? MAPDIR_S : MAPDIR_N;
  }
  if (dx > 0) {
    return dy > 0 ? MAPDIR_SE : MAPDIR_NE;
  }
  return dy > 0 ? MAPDIR_SW : MAPDIR_NW;
}

const char* DirName(int dir) {
  static const char* kNames[MAPDIR_COUNT] = {"S", "N", "E", "W", "SE", "NE", "NW", "SW"};
  return kNames[dir];
}

SDL_Texture* CreateTextureFromImage(SDL_Renderer* renderer, const RgbaImage& img) {
  SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                                       static_cast<int>(img.width), static_cast<int>(img.height));
  if (tex == nullptr) {
    return nullptr;
  }
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  SDL_UpdateTexture(tex, nullptr, img.pixels.data(), static_cast<int>(img.width) * 4);
  return tex;
}

}  // namespace

bool MapScene::LoadMapArchive(const std::string& gameDir) {
  hugePath_ = FindFileCi(gameDir, "huge.lmf");
  if (hugePath_.empty()) {
    SDL_Log("mapscene: huge.lmf not found, collision disabled");
  }
  videoDir_ = gameDir + "/../video/";
  mapTswPath_ = FindFileCi(gameDir, "all_map2.tsw");
  if (mapTswPath_.empty()) {
    SDL_Log("mapscene: all_map2.tsw not found under %s", gameDir.c_str());
    return false;
  }
  if (!mapTsw_.Load(mapTswPath_)) {
    SDL_Log("mapscene: map tsw load failed: %s", mapTswPath_.c_str());
    return false;
  }
  SDL_Log("mapscene: map tsw loaded records=%zu", mapTsw_.Records().size());
  return true;
}

// TSW record names carry the map id as a decimal prefix ("01伏魔山樹林" -> 1).
// 世界坐标：背景 640x400 铺满，chunk 的 W×H 格映射到整张背景上
void MapScene::SetGridForMap(int mapId) {
  gridW_ = 80;
  gridH_ = 30;
  GridDims(mapId, &gridW_, &gridH_);
  if (gridW_ <= 0) gridW_ = 80;
  if (gridH_ <= 0) gridH_ = 30;
  cellW_ = static_cast<float>(mapW_) / static_cast<float>(gridW_);
  cellH_ = static_cast<float>(mapH_) / static_cast<float>(gridH_);
  if (!(cellW_ > 0.05f)) cellW_ = 8.0f;
  if (!(cellH_ > 0.05f)) cellH_ = 8.0f;
  SDL_Log("mapscene: grid %dx%d cell=(%.2f,%.2f) bg=%dx%d", gridW_, gridH_, cellW_, cellH_, mapW_,
          mapH_);
}


// 丢弃 GPU 纹理指针（renderer 销毁前调用，避免误销毁/悬挂）
void MapScene::ForgetTextures() {
  mapTexture_ = nullptr;
  for (int d = 0; d < MAPDIR_COUNT; ++d) {
    sheets_[d].frames.clear();
  }
  spellFx_.ForgetTextures();   // 法术动画的纹理也属于旧 renderer
  bik_.ForgetTexture();        // 过场电影的纹理同上（播片中途重建 renderer 也不会野指针）
}


// 载入中文位图字模：npcfont_l8.bin 是 6144x288 的单通道 alpha，这里展开成白色+alpha 的纹理
bool MapScene::LoadChineseFont(const std::string& filesDir) {
  // ArkTS 的 ctx.filesDir 是「模块级」目录（haps/entry/files），而 GetAppFilesDir() 是应用级，
  // 两个都可能，按顺序试。
  const std::string candidates[] = {
      filesDir + "/npcfont_l8.bin",
      "/data/storage/el2/base/haps/entry/files/npcfont_l8.bin",
  };
  FILE* f = nullptr;
  std::string path;
  for (const std::string& c : candidates) {
    f = std::fopen(c.c_str(), "rb");
    if (f != nullptr) {
      path = c;
      break;
    }
  }
  if (f == nullptr) {
    SDL_Log("mapscene: chinese font missing (tried %s)", candidates[0].c_str());
    return false;
  }
  const int aw = tzh::kGlyphTable.atlasW;
  const int ah = tzh::kGlyphTable.atlasH;
  std::vector<uint8_t> alpha(static_cast<size_t>(aw) * ah);
  const size_t got = std::fread(alpha.data(), 1, alpha.size(), f);
  std::fclose(f);
  if (got != alpha.size()) {
    SDL_Log("mapscene: chinese font short read %zu/%zu", got, alpha.size());
    return false;
  }
  std::vector<uint8_t> rgba(alpha.size() * 4);
  for (size_t i = 0; i < alpha.size(); ++i) {
    rgba[i * 4] = 255;
    rgba[i * 4 + 1] = 255;
    rgba[i * 4 + 2] = 255;
    rgba[i * 4 + 3] = alpha[i];
  }
  SDL_Texture* tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, aw, ah);
  if (tex == nullptr) {
    SDL_Log("mapscene: chinese font texture failed (%s)", SDL_GetError());
    return false;
  }
  SDL_UpdateTexture(tex, nullptr, rgba.data(), aw * 4);
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  fontTex_ = tex;
  SDL_Log("mapscene: chinese font loaded %dx%d glyphs=%d", aw, ah, tzh::kCompiledGlyphCount);
  return true;
}

namespace {
// UTF-8 解码一个码点，返回消耗的字节数
int DecodeUtf8(const std::string& s, size_t i, unsigned int* cp) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
    *cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
    return 2;
  }
  if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
    *cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
          (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
    return 3;
  }
  if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
    *cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
          ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
          (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
    return 4;
  }
  *cp = '?';
  return 1;
}

// VM 的 Talk 文本是 Big5 原文（StoryVm.h: Event.text），还夹着原版控制码。
// 与 tools/gen_npctext.py 同一套规则：%N 拆行；其余 %X（%C 颜色、%S/%G/%B/%K/%T/%P…）
// 连同后面的数字参数一起丢掉；空行丢掉。转好的每条 UTF-8 台词追加进 out。
void AppendVmTalkLines(const std::string& big5, std::vector<std::string>* out) {
  // Big5 双字节最多变 3 字节 UTF-8，再留 1 字节 NUL，按输入长度算容量，不设固定上限
  const int cap = static_cast<int>(big5.size()) * 3 + 1;
  std::vector<char> buf(static_cast<size_t>(cap));
  const int n = Big5ToUtf8(reinterpret_cast<const uint8_t*>(big5.data()),
                           static_cast<int>(big5.size()), buf.data(), cap);
  if (n <= 0) {
    return;
  }
  std::string clean;
  clean.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    if (buf[static_cast<size_t>(i)] != '%' || i + 1 >= n) {
      clean += buf[static_cast<size_t>(i)];
      continue;
    }
    const char c = buf[static_cast<size_t>(i) + 1];
    ++i;
    if (c == '%') {  // %% 是字面百分号
      clean += '%';
      continue;
    }
    if (c < 'A' || c > 'Z') {  // 不是控制码，原样保留
      clean += '%';
      clean += c;
      continue;
    }
    if (c == 'N') {
      clean += '\n';
    }
    // 其余控制码（%C5 之类）带数字参数，一起跳过
    while (i + 1 < n && buf[static_cast<size_t>(i) + 1] >= '0' &&
           buf[static_cast<size_t>(i) + 1] <= '9') {
      ++i;
    }
  }
  size_t start = 0;
  while (start <= clean.size()) {
    size_t nl = clean.find('\n', start);
    if (nl == std::string::npos) {
      nl = clean.size();
    }
    const std::string line = clean.substr(start, nl - start);
    const size_t b = line.find_first_not_of(" \t\r");
    const size_t e = line.find_last_not_of(" \t\r");
    if (b != std::string::npos) {
      out->push_back(line.substr(b, e - b + 1));
    }
    if (nl == clean.size()) {
      break;
    }
    start = nl + 1;
  }
}
}  // namespace

// 用位图字模画一行/多行中文；返回占用高度
void MapScene::DrawChinese(SDL_Renderer* renderer, int x, int y, float scale,
                           const std::string& text, int maxWidth, int* outHeight) {
  if (fontTex_ == nullptr) {
    if (outHeight != nullptr) {
      *outHeight = 0;
    }
    return;
  }
  const float cw = static_cast<float>(tzh::kGlyphTable.cellW) * scale;
  const float chh = static_cast<float>(tzh::kGlyphTable.cellH) * scale;
  // 不变量：中文字模纹理的 alpha 永远是 255（全不透明）。
  // 2026-12-05 P0 就是这条被破坏：伤害飘字把 fontTex_ 的 alpha 调低后不复位，
  // 打一下之后整屏中文（敌人名/菜单/日志/结算）都淡到看不见，只剩数字。
  // 需要淡出的文字走 FontAtlas::DrawText(..., alpha)，那是另一张纹理。
  SDL_SetTextureAlphaMod(fontTex_, 255);
  float cx = static_cast<float>(x);
  float cy = static_cast<float>(y);
  size_t i = 0;
  while (i < text.size()) {
    unsigned int cp = 0;
    const int used = DecodeUtf8(text, i, &cp);
    i += static_cast<size_t>(used);
    if (cp == '\n') {
      cx = static_cast<float>(x);
      cy += chh;
      continue;
    }
    if (maxWidth > 0 && cx + cw > static_cast<float>(x + maxWidth)) {
      cx = static_cast<float>(x);
      cy += chh;
    }
    const int idx = tzh::GlyphIndexFor(cp);
    if (idx >= 0) {
      const int col = idx % tzh::kGlyphTable.cols;
      const int row = idx / tzh::kGlyphTable.cols;
      SDL_FRect src{static_cast<float>(col * tzh::kGlyphTable.cellW),
                    static_cast<float>(row * tzh::kGlyphTable.cellH),
                    static_cast<float>(tzh::kGlyphTable.cellW),
                    static_cast<float>(tzh::kGlyphTable.cellH)};
      SDL_FRect dst{cx, cy, cw, chh};
      SDL_RenderTexture(renderer, fontTex_, &src, &dst);
    }
    cx += cw;
  }
  if (outHeight != nullptr) {
    *outHeight = static_cast<int>(cy - y + chh);
  }
}

// 繁/简偏好：存在 files/zh.txt（一行 hans 或 trad），默认繁体
void MapScene::LoadZhPref() {
  const std::string path = GetAppFilesDir() + "/zh.txt";
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) {
    zhHans_ = false;
    return;
  }
  char buf[16] = {0};
  const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  if (n == 0) {
    zhHans_ = false;
    return;
  }
  zhHans_ = (std::string(buf, n).find("hans") != std::string::npos);
  SDL_Log("mapscene: text mode = %s", zhHans_ ? "hans" : "trad");
}

void MapScene::SaveZhPref() {
  const std::string path = GetAppFilesDir() + "/zh.txt";
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) {
    return;
  }
  const char* s = zhHans_ ? "hans\n" : "trad\n";
  std::fwrite(s, 1, std::strlen(s), f);
  std::fclose(f);
}

void MapScene::ToggleZh() {
  zhHans_ = !zhHans_;
  zhToastMs_ = 2000;
  SaveZhPref();
  SDL_Log("mapscene: text mode -> %s", zhHans_ ? "hans (简体)" : "trad (繁体)");
  // 已经开着的对话重新取一遍
  if (!talkLines_.empty()) {
    NpcTalkLines(mapId_, talkRole_, &talkLines_);
    if (talkLine_ >= static_cast<int>(talkLines_.size())) {
      talkLine_ = 0;
    }
  }
}

// 对话选项（JSEL）：显示一组可选项，上下切换、回车确认。
// 现在只是交互层；等 W43 解出 0x57 的操作数结构后，由脚本 VM 调这里并拿返回值。
void MapScene::ShowChoices(const std::vector<std::string>& choices) {
  talkChoices_ = choices;
  talkChoiceSel_ = 0;
  SDL_Log("mapscene: choices %zu", talkChoices_.size());
}

void MapScene::CloseChoices() {
  talkChoices_.clear();
  talkChoiceSel_ = 0;
}

// 中英文混排：ASCII 用 8x8 位图字体，中文用位图字模
void MapScene::DrawMixedText(SDL_Renderer* renderer, const FontAtlas& font, int x, int y,
                             float scale, const std::string& text) {
  float cx = static_cast<float>(x);
  size_t i = 0;
  const int asciiScale = (scale >= 1.0f) ? static_cast<int>(scale) : 2;
  while (i < text.size()) {
    unsigned int cp = 0;
    const int used = DecodeUtf8(text, i, &cp);
    if (used <= 0) {
      break;
    }
    const std::string one = text.substr(i, static_cast<size_t>(used));
    i += static_cast<size_t>(used);
    if (cp < 0x80) {
      font.DrawText(renderer, static_cast<int>(cx),
                    static_cast<int>(y + 7.0f * scale), asciiScale, one);
      cx += 8.0f * static_cast<float>(asciiScale);
    } else if (fontTex_ != nullptr) {
      DrawChinese(renderer, static_cast<int>(cx), y, scale, one, 0, nullptr);
      cx += 24.0f * scale;
    } else {
      cx += 8.0f;
    }
  }
}

// 查 (map, role) 的台词，填进 out；返回行数
int MapScene::NpcTalkLines(int mapId, int role, std::vector<std::string>* out) {
  out->clear();
  for (int i = 0; i < tzh::kCompiledNpcTalkCount; ++i) {
    const tzh::CompiledNpcTalk& t = tzh::kCompiledNpcTalks[i];
    if (t.mapId != mapId || t.role != role) {
      continue;
    }
    std::vector<std::string> raw;
    const int poolCount = zhHans_ ? tzh::kNpcTalkLineCountHans : tzh::kNpcTalkLineCount;
    for (int k = 0; k < t.lineCount && t.lineStart + k < poolCount; ++k) {
      raw.push_back(zhHans_ ? tzh::kNpcTalkLinesHans[t.lineStart + k]
                            : tzh::kNpcTalkLines[t.lineStart + k]);
    }
    // 原版按固定文本框宽度断行，这里把断开的半句并回去，交给引擎按屏幕宽度重新折行
    std::string cur;
    for (const std::string& line : raw) {
      if (cur.empty()) {
        cur = line;
      } else {
        cur += line;
      }
      if (cur.empty()) {
        continue;
      }
      // 句末标点（UTF-8 尾部）：。！？…」』─）等
      const std::string tail = cur.size() >= 3 ? cur.substr(cur.size() - 3) : cur;
      const bool endsSentence = tail == "\xE3\x80\x82" ||  // 。
                               tail == "\xEF\xBC\x81" ||  // ！
                               tail == "\xEF\xBC\x9F" ||  // ？
                               tail == "\xE2\x80\xA6" ||  // …
                               tail == "\xE3\x80\x8D" ||  // 」
                               tail == "\xE3\x80\x8F" ||  // 』
                               tail == "\xE2\x94\x80" ||  // ─
                               cur.back() == '.' || cur.back() == '!' || cur.back() == '?';
      if (endsSentence) {
        out->push_back(cur);
        cur.clear();
      }
    }
    if (!cur.empty()) {
      out->push_back(cur);
    }
    return static_cast<int>(out->size());
  }
  return 0;
}

// 按 MAPS.dat 角色表把当前图的 NPC 摆上去（actor+2=正面, actor+3=背面）
void MapScene::LoadNpcs(int mapId) {
  npcs_.clear();
  if (charTsw_.Records().empty()) {
    return;
  }
  int skippedBig = 0;
  int missingSheet = 0;
  for (int i = 0; i < tzh::kCompiledNpcRangeCount; ++i) {
    const tzh::CompiledNpcRange& r = tzh::kCompiledNpcRanges[i];
    if (r.mapId != mapId) {
      continue;
    }
    for (int k = 0; k < r.count; ++k) {
      const tzh::CompiledNpc& n = tzh::kCompiledNpcs[r.start + k];
      if (n.actor <= 0) {
        continue;  // 无效 actor
      }
      // 2026-12-05 复核：这里原来有一句 `n.actor == 5 → 跳过（主角自己）`，是错的。
      // actor 5 的正面/背面贴图就是 seq 7/8（解码看过：一位执扇的女性 NPC），
      // 主角用的是 seq 61~68，跟 actor 5 无关。
      // 那句判断导致 map 8 唯一的 NPC、以及 map 10/12 各一个 NPC 被静默丢掉（W52 QA 报的「NPC 少 1 个」）。
      const bool back = n.dir >= 4;  // 朝上的一组用背面
      const int seq = n.actor + (back ? 3 : 2);
      auto it = npcSheets_.find(seq);
      if (it == npcSheets_.end()) {
        Sheet sh = LoadSheetBySeq(renderer_, charTsw_, static_cast<uint32_t>(seq), false);
        it = npcSheets_.emplace(seq, std::move(sh)).first;
      }
      const Sheet& sh = it->second;
      if (sh.frames.empty()) {
        // 别静默丢：全表 1510 条里有 102 条的 actor 指向图集里不存在的 seq
        // （多半是 actor id > 1905 的记录，字段语义可能不是「actor」）。先把数字报出来。
        ++missingSheet;
        continue;
      }
      // 有些 actor 指向的是立绘或大场景图（如 177x161），画在地图上比例会完全不对，跳过
      if (sh.frameW > 64 || sh.frameH > 112) {
        ++skippedBig;
        continue;
      }
      NpcSprite sp;
      sp.x = static_cast<float>(n.gx) * 16.0f;
      sp.y = static_cast<float>(n.gy) * 16.0f;
      sp.tex = sh.frames[0];
      sp.w = sh.bboxW > 0 ? sh.bboxW : sh.frameW;
      sp.h = sh.bboxH > 0 ? sh.bboxH : sh.frameH;
      sp.srcX = sh.bboxX;
      sp.srcY = sh.bboxY;
      sp.role = n.role;
      sp.script = n.script;
      npcs_.push_back(sp);
    }
    break;
  }
  SDL_Log("mapscene: npc map=%d drawn=%zu skipped=%d (立绘/大图) missing=%d (图集缺 seq)",
          mapId, npcs_.size(), skippedBig, missingSheet);
}

// 按 y 深度分两批画（主角之前 / 之后）
void MapScene::DrawNpcs(SDL_Renderer* renderer, float camX, float camY, float playerY, bool beforePlayer) {
  for (const NpcSprite& n : npcs_) {
    const bool behind = n.y <= playerY;
    if (behind != beforePlayer) {
      continue;
    }
    const float w = static_cast<float>(n.w) * kMapScale;
    const float h = static_cast<float>(n.h) * kMapScale;
    SDL_FRect src{static_cast<float>(n.srcX), static_cast<float>(n.srcY),
                  static_cast<float>(n.w), static_cast<float>(n.h)};
    SDL_FRect dst{(n.x - camX) * kMapScale - w / 2.0f, (n.y - camY) * kMapScale - h, w, h};
    SDL_RenderTexture(renderer, n.tex, &src, &dst);
  }
}

// renderer 被重建（Surface 失效恢复）后重载全部纹理
void MapScene::ReloadAfterRendererChange(SDL_Renderer* renderer, const std::string& gameDir) {
  renderer_ = renderer;
  mapTexture_ = nullptr;  // 属于已销毁的 renderer
  for (int d = 0; d < MAPDIR_COUNT; ++d) {
    sheets_[d].frames.clear();  // 旧纹理属于已销毁的 renderer
  }
  battleSheets_.clear();        // 同上
  itemIconTex_.clear();         // 图标纹理也属于旧 renderer
  spellFx_.ForgetTextures();    // 法术动画纹理同上
  const int keepId = mapId_ > 0 ? mapId_ : 8;
  const float gx = posX_ / (cellW_ > 0.05f ? cellW_ : 16.0f);
  const float gy = posY_ / (cellH_ > 0.05f ? cellH_ : 16.0f);
  LoadCharacter(renderer, gameDir);
  LoadMapById(keepId, gx, gy);
  SDL_Log("mapscene: reloaded after renderer change (map=%d)", keepId);
}

// 从 chunk 自带瓦片池拼出背景（newpal-rebirth 的 LMF 格式）：
//   H+0x38 背景块：u32 chunkUnpacked, u32 totalTilesBytes, @+0x10 起 (u32 offRelMap, u32 packed) 对
//   每块 LZO1X -> 16x16 RGB555 瓦片（512B/块）
//   瓦片网格 u32[w*h*layers] @map+0x118，低 16 位 = 瓦片号
// 世界尺寸 = w*16 x h*16，格 = 16px。
bool MapScene::LoadChunkMap(int mapId) {
  const tzh::CompiledMapChunk* meta = nullptr;
  for (int i = 0; i < tzh::kCompiledMapChunkCount; ++i) {
    if (tzh::kCompiledMapChunks[i].mapId == mapId) {
      meta = &tzh::kCompiledMapChunks[i];
      break;
    }
  }
  if (meta == nullptr || hugePath_.empty()) {
    return false;
  }
  FILE* f = std::fopen(hugePath_.c_str(), "rb");
  if (f == nullptr) {
    return false;
  }
  std::vector<uint8_t> chunk(meta->size);
  bool readOk = false;
  if (std::fseek(f, static_cast<long>(meta->offset), SEEK_SET) == 0 &&
      std::fread(chunk.data(), 1, chunk.size(), f) == chunk.size()) {
    readOk = true;
  }
  std::fclose(f);
  if (!readOk || chunk.size() < 0x400 || std::memcmp(chunk.data(), "MSF3", 4) != 0) {
    return false;
  }
  auto u16at = [&](size_t o) -> uint32_t { return static_cast<uint32_t>(chunk[o]) | (static_cast<uint32_t>(chunk[o + 1]) << 8); };
  auto u32at = [&](size_t o) -> uint32_t {
    return static_cast<uint32_t>(chunk[o]) | (static_cast<uint32_t>(chunk[o + 1]) << 8) |
           (static_cast<uint32_t>(chunk[o + 2]) << 16) | (static_cast<uint32_t>(chunk[o + 3]) << 24);
  };
  const size_t H = 4;  // 头从 map+4 开始
  const size_t cellsOff = u32at(H + 0x08);
  const size_t cellsPacked = u32at(H + 0x0C);
  const size_t bgOff = u32at(H + 0x38);
  const int w = static_cast<int>(u16at(H + 0x100));
  const int h = static_cast<int>(u16at(H + 0x102));
  int layers = static_cast<int>(u16at(H + 0x108));
  if (layers <= 0) {
    layers = 1;
  }
  if (w <= 0 || h <= 0 || w > 400 || h > 400) {
    return false;
  }
  const size_t cells = static_cast<size_t>(w) * static_cast<size_t>(h);

  // 1) 格子属性（LZO，解出 w*h*8，前 w*h 个 u32 是属性字）
  std::vector<uint8_t> cellRaw(cells * 8);
  size_t cellGot = 0;
  if (cellsOff == 0 || cellsPacked == 0 ||
      !tzh::LzoDecompress(chunk.data() + cellsOff, cellsPacked, cellRaw.data(), cellRaw.size(), &cellGot) ||
      cellGot < cells * 4) {
    SDL_Log("mapscene: cells lzo failed map=%d", mapId);
    return false;
  }
  gridW_ = w;
  gridH_ = h;
  solidW_ = w;
  solidH_ = h;
  solidBits_.assign((cells + 7) / 8, 0);
  // D43：正常地图走的是这条 chunk 路径（LoadSolidGrid 只在 chunk 解不出时兜底）。
  // 格子属性字的低 8 位就是区域号 rid，这里和实心位同一趟循环记下来。
  regionId_.assign(cells, 0);
  int blockedCells = 0;
  int regionCells = 0;
  for (size_t i = 0; i < cells; ++i) {
    const uint32_t v = static_cast<uint32_t>(cellRaw[i * 4]) | (static_cast<uint32_t>(cellRaw[i * 4 + 1]) << 8) |
                       (static_cast<uint32_t>(cellRaw[i * 4 + 2]) << 16) | (static_cast<uint32_t>(cellRaw[i * 4 + 3]) << 24);
    regionId_[i] = static_cast<uint8_t>(v & 0xFFu);
    if (regionId_[i] != 0) {
      ++regionCells;
    }
    if ((v & kSolidMask) != 0) {  // bit30 = 实心（bit23 预留动态占用，本数据为 0）
      solidBits_[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
      ++blockedCells;
    }
  }
  SDL_Log("mapscene: chunk map=%d regionCells=%d", mapId, regionCells);

  // 2) 背景瓦片池
  if (bgOff == 0 || bgOff + 0x20 > chunk.size()) {
    SDL_Log("mapscene: bg block missing map=%d", mapId);
    return false;
  }
  const size_t bgBase = bgOff;
  const uint32_t chunkUnpacked = u32at(bgBase + 4);
  const uint32_t totalTiles = u32at(bgBase + 8);
  std::vector<uint8_t> tiles;
  tiles.reserve(totalTiles);
  for (int k = 0; k < 120; ++k) {
    if (tiles.size() >= totalTiles) {
      break;
    }
    const size_t pOff = bgBase + 0x10 + static_cast<size_t>(k) * 8;
    if (pOff + 8 > chunk.size()) {
      break;
    }
    const uint32_t off = u32at(pOff);
    const uint32_t packed = u32at(pOff + 4);
    if (off == 0 || packed == 0) {
      break;
    }
    if (off + packed > chunk.size()) {
      break;
    }
    std::vector<uint8_t> out(chunkUnpacked == 0 ? 1 << 20 : chunkUnpacked);
    size_t got = 0;
    if (!tzh::LzoDecompress(chunk.data() + off, packed, out.data(), out.size(), &got)) {
      SDL_Log("mapscene: bg chunk %d lzo failed map=%d", k, mapId);
      break;
    }
    tiles.insert(tiles.end(), out.begin(), out.begin() + static_cast<long>(got));
  }
  if (tiles.size() < totalTiles) {
    SDL_Log("mapscene: bg tiles short map=%d got=%zu want=%u", mapId, tiles.size(), totalTiles);
  }

  // 3) 按瓦片网格拼出整张背景
  const int pw = w * 16;
  const int ph = h * 16;
  RgbaImage img;
  img.width = static_cast<uint32_t>(pw);
  img.height = static_cast<uint32_t>(ph);
  img.pixels.assign(static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4, 0);
  const size_t gridBytes = cells * 4 * static_cast<size_t>(layers);
  if (0x118 + gridBytes > chunk.size()) {
    SDL_Log("mapscene: tile grid out of range map=%d", mapId);
    return false;
  }
  int drawn = 0;
  for (int cy = 0; cy < h; ++cy) {
    for (int cx = 0; cx < w; ++cx) {
      const size_t gi = 0x118 + (static_cast<size_t>(cy) * static_cast<size_t>(w) + static_cast<size_t>(cx)) * 4;
      const uint32_t tv = u32at(gi);
      const size_t tileBase = static_cast<size_t>(tv & 0xFFFFu) * 512;
      if (tileBase + 512 > tiles.size()) {
        continue;
      }
      ++drawn;
      uint8_t* dst = img.pixels.data() + (static_cast<size_t>(cy) * 16 * pw + static_cast<size_t>(cx) * 16) * 4;
      for (int y = 0; y < 16; ++y) {
        const uint8_t* src = tiles.data() + tileBase + static_cast<size_t>(y) * 32;
        uint8_t* row = dst + static_cast<size_t>(y) * pw * 4;
        for (int x = 0; x < 16; ++x) {
          const uint16_t c16 = static_cast<uint16_t>(src[x * 2]) | (static_cast<uint16_t>(src[x * 2 + 1]) << 8);
          const uint8_t r5 = static_cast<uint8_t>((c16 >> 10) & 0x1F);
          const uint8_t g5 = static_cast<uint8_t>((c16 >> 5) & 0x1F);
          const uint8_t b5 = static_cast<uint8_t>(c16 & 0x1F);
          row[x * 4] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
          row[x * 4 + 1] = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
          row[x * 4 + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
          row[x * 4 + 3] = 255;
        }
      }
    }
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  if (tex == nullptr) {
    SDL_Log("mapscene: chunk bg texture failed map=%d", mapId);
    return false;
  }
  if (mapTexture_ != nullptr) {
    SDL_DestroyTexture(mapTexture_);
  }
  mapTexture_ = tex;
  mapW_ = pw;
  mapH_ = ph;
  cellW_ = 16.0f;
  cellH_ = 16.0f;
  SDL_Log("mapscene: chunk map=%d %dx%d cells -> %dx%d px, tiles=%zu drawn=%d blocked=%d", mapId, w, h,
          pw, ph, tiles.size(), drawn, blockedCells);
  LoadNpcs(mapId);
  return true;
}

// 从 huge.lmf 取该图的 chunk，LZO 解出属性网格，记录实心位（tile & 0x40000000）
bool MapScene::LoadSolidGrid(int mapId) {
  solidBits_.clear();
  regionId_.clear();   // D43：同一次解压顺手记录每格 rid，别让上一张图的数据残留
  solidW_ = 0;
  solidH_ = 0;
  if (hugePath_.empty()) {
    return false;
  }
  const tzh::CompiledMapChunk* meta = nullptr;
  for (int i = 0; i < tzh::kCompiledMapChunkCount; ++i) {
    if (tzh::kCompiledMapChunks[i].mapId == mapId) {
      meta = &tzh::kCompiledMapChunks[i];
      break;
    }
  }
  if (meta == nullptr) {
    SDL_Log("mapscene: solid grid map=%d 不在 MapChunkIndex（无 chunk，见 map445）", mapId);
    return false;
  }
  FILE* f = std::fopen(hugePath_.c_str(), "rb");
  if (f == nullptr) {
    return false;
  }
  std::vector<uint8_t> chunk(meta->size);
  bool ok = false;
  if (std::fseek(f, static_cast<long>(meta->offset), SEEK_SET) == 0 &&
      std::fread(chunk.data(), 1, chunk.size(), f) == chunk.size()) {
    ok = true;
  }
  std::fclose(f);
  if (!ok || chunk.size() < 0x120) {
    return false;
  }
  const size_t tableEnd = static_cast<size_t>(chunk[0xC]) | (static_cast<size_t>(chunk[0xD]) << 8) |
                          (static_cast<size_t>(chunk[0xE]) << 16) | (static_cast<size_t>(chunk[0xF]) << 24);
  const size_t gridEnd = static_cast<size_t>(chunk[0x14]) | (static_cast<size_t>(chunk[0x15]) << 8) |
                         (static_cast<size_t>(chunk[0x16]) << 16) | (static_cast<size_t>(chunk[0x17]) << 24);
  const int W = meta->gridW;
  const int H = meta->gridH;
  if (tableEnd == 0 || gridEnd <= tableEnd || gridEnd > chunk.size()) {
    return false;
  }
  const size_t cells = static_cast<size_t>(W) * static_cast<size_t>(H);
  std::vector<uint8_t> grid(cells * 4);
  size_t got = 0;
  if (!tzh::LzoDecompress(chunk.data() + tableEnd, gridEnd - tableEnd, grid.data(), grid.size(), &got)) {
    SDL_Log("mapscene: solid lzo failed map=%d", mapId);
    return false;
  }
  if (got != grid.size()) {
    return false;
  }
  solidW_ = W;
  solidH_ = H;
  solidBits_.assign((cells + 7) / 8, 0);
  // D43：同一份属性网格里，低 8 位就是区域号 rid（高位的 0x40000000 是实心标志）。
  // 原版每帧读脚下格子的低 8 位来判「是否踏入某个区域」。
  regionId_.assign(cells, 0);
  int blocked = 0;
  int regionCells = 0;
  for (size_t i = 0; i < cells; ++i) {
    const uint32_t v = static_cast<uint32_t>(grid[i * 4]) |
                       (static_cast<uint32_t>(grid[i * 4 + 1]) << 8) |
                       (static_cast<uint32_t>(grid[i * 4 + 2]) << 16) |
                       (static_cast<uint32_t>(grid[i * 4 + 3]) << 24);
    regionId_[i] = static_cast<uint8_t>(v & 0xFFu);
    if (regionId_[i] != 0) {
      ++regionCells;
    }
    if ((v & kSolidMask) != 0) {
      solidBits_[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
      ++blocked;
    }
  }
  SDL_Log("mapscene: solid map=%d %dx%d blocked=%d regionCells=%d", mapId, W, H, blocked,
          regionCells);
  return true;
}

// D43：脚下格子的区域号（chunk 属性网格低 8 位）。坐标口径与 CanStand 一致：
// posX_/cellW_ 得到格子列、posY_/cellH_ 得到格子行。没有 chunk / 越界 / rid=0 都返回 0。
int MapScene::RegionRidAt(float mapX, float mapY) const {
  if (regionId_.empty() || solidW_ <= 0 || solidH_ <= 0 || cellW_ <= 0.0f || cellH_ <= 0.0f) {
    return 0;
  }
  const int cx = static_cast<int>(std::floor(mapX / cellW_));
  const int cy = static_cast<int>(std::floor(mapY / cellH_));
  if (cx < 0 || cy < 0 || cx >= solidW_ || cy >= solidH_) {
    return 0;
  }
  const size_t idx = static_cast<size_t>(cy) * static_cast<size_t>(solidW_) + static_cast<size_t>(cx);
  if (idx >= regionId_.size()) {
    return 0;   // 防御：rid 表与 solid 尺寸不一致时宁可不触发
  }
  return regionId_[idx];
}

// 单格可走（格坐标）。fail-closed：碰撞网格没解出来 / 越界 → 一律不可走。
// 原版 FreeTile 假定 grid 一定有效；我们这边任何 LZO/IO/缺表失败都不能退化成「整图没墙」。
bool MapScene::CanStandCell(int cx, int cy) const {
  if (solidBits_.empty() || solidW_ <= 0 || solidH_ <= 0) {
    return false;
  }
  if (cx < 0 || cy < 0 || cx >= solidW_ || cy >= solidH_) {
    return false;
  }
  const size_t idx = static_cast<size_t>(cy) * static_cast<size_t>(solidW_) + static_cast<size_t>(cx);
  return ((solidBits_[idx >> 3] >> (idx & 7)) & 1u) == 0;
}

// 站在 (mapX,mapY) 是否可以：只认脚下格 bit30（原版口径：角色占 1 格、没有半径、不判 NPC）。
// 旧实现的「出口矩形 ±2 格放行」已删除——它把 20,398 个原版实心格（含 5,962 个边框格）变成可走，
// 是穿墙/叠建筑/走出边界的主因。出口现在靠脚下格的 rid 触发（CheckRegionTrigger），
// 不再需要为了「踩得到出口」而放行实心格。
bool MapScene::CanStand(float mapX, float mapY) const {
  if (cellW_ <= 0.0f || cellH_ <= 0.0f) {
    return false;
  }
  return CanStandCell(static_cast<int>(std::floor(mapX / cellW_)),
                      static_cast<int>(std::floor(mapY / cellH_)));
}

// 一步位移（像素）：目标格必须可走；单帧位移 > 16px 时切段逐段判定（防低帧率跨墙）；
// 斜向还要求两侧正交格都可走（原版 TakeNoncrossRing：禁止从两个实心格的夹角挤过去）。
// 返回 true = 至少走了一段；false = 第一步就被挡住，posX_/posY_ 原样不动。
bool MapScene::StepMove(float dx, float dy) {
  if (std::fabs(dx) < kCollisionEps && std::fabs(dy) < kCollisionEps) {
    return false;
  }
  const float maxStep = (cellW_ > 0.0f) ? std::min(kMaxCollisionStep, cellW_) : kMaxCollisionStep;
  const float startX = posX_;
  const float startY = posY_;
  float remainX = dx;
  float remainY = dy;
  for (int guard = 0; guard < 256; ++guard) {
    if (std::fabs(remainX) < kCollisionEps && std::fabs(remainY) < kCollisionEps) {
      break;
    }
    const float sx = std::min(std::max(remainX, -maxStep), maxStep);
    const float sy = std::min(std::max(remainY, -maxStep), maxStep);
    bool moved = false;
    if (CanStand(posX_ + sx, posY_ + sy)) {
      bool cornerOk = true;
      if (cellW_ > 0.0f && cellH_ > 0.0f) {
        const int cx0 = static_cast<int>(std::floor(posX_ / cellW_));
        const int cy0 = static_cast<int>(std::floor(posY_ / cellH_));
        const int cx1 = static_cast<int>(std::floor((posX_ + sx) / cellW_));
        const int cy1 = static_cast<int>(std::floor((posY_ + sy) / cellH_));
        if (cx1 != cx0 && cy1 != cy0) {
          cornerOk = CanStandCell(cx1, cy0) && CanStandCell(cx0, cy1);
        }
      }
      if (cornerOk) {
        posX_ += sx;
        posY_ += sy;
        remainX -= sx;
        remainY -= sy;
        moved = true;
      }
    }
    // 斜向被挡（墙角/目标实心）→ 退化成单轴沿墙滑；单轴每一步本身仍然必须落在可走格。
    if (!moved && std::fabs(sx) >= kCollisionEps && CanStand(posX_ + sx, posY_)) {
      posX_ += sx;
      remainX -= sx;
      moved = true;
    }
    if (!moved && std::fabs(sy) >= kCollisionEps && CanStand(posX_, posY_ + sy)) {
      posY_ += sy;
      remainY -= sy;
      moved = true;
    }
    if (!moved) {
      break;
    }
  }
  return std::fabs(posX_ - startX) > kCollisionEps || std::fabs(posY_ - startY) > kCollisionEps;
}

// 地图 → chunk 格子尺寸（决定世界坐标换算）
bool MapScene::GridDims(int mapId, int* w, int* h) const {
  for (int i = 0; i < tzh::kCompiledMapGridCount; ++i) {
    if (tzh::kCompiledMapGrids[i].mapId == mapId) {
      *w = tzh::kCompiledMapGrids[i].gridW;
      *h = tzh::kCompiledMapGrids[i].gridH;
      return true;
    }
  }
  return false;
}

// 地图名 == 背景名（去掉两位序号）的那些地图，直接查到确定背景；查不到返回 -1。
int MapScene::IndexByTheme(int mapId) const {
  for (int i = 0; i < tzh::kCompiledMapThemeCount; ++i) {
    if (tzh::kCompiledMapThemes[i].mapId == mapId) {
      return tzh::kCompiledMapThemes[i].bgIndex;
    }
  }
  return -1;
}

int MapScene::IndexByMapId(int mapId) const {
  const std::vector<TswRecord>& recs = mapTsw_.Records();
  for (size_t i = 0; i < recs.size(); ++i) {
    const std::string& n = recs[i].name;
    int value = 0;
    size_t k = 0;
    while (k < n.size() && n[k] >= '0' && n[k] <= '9') {
      value = value * 10 + (n[k] - '0');
      ++k;
    }
    if (k > 0 && value == mapId) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool MapScene::LoadMapById(int mapId, float gridX, float gridY) {
  if (renderer_ == nullptr) {
    return false;
  }
  // 换图后第一帧先对齐格号，不能把「出生点所在格」算成走了一步（换图/读档都会走这里）。
  encounterGridX_ = -1;
  encounterGridY_ = -1;
  // D43：换图前先丢掉上一张图的 rid 表；后面 LoadChunkMap / LoadSolidGrid 任一条成功
  // 都会重新填。若两条都失败，RegionRidAt 返回 0，不会拿旧图的 rid 误触发。
  regionId_.clear();
  // 碰撞网格缺失 = fail-closed（CanStand 全 false）。原版没有「解不出就放行」的分支；
  // 我们这边任何 LZO/IO/缺表失败都必须留下一条显眼日志，否则整张图会变成「没有墙」。
  auto logCollisionFailClosed = [&]() {
    if (solidBits_.empty()) {
      SDL_Log("mapscene: ERROR map=%d 没有可用的碰撞网格（chunk 缺失/解压失败），"
              "fail-closed: 整图不可走（见 collision_probe）", mapId);
    }
  };
  // 正路：背景、属性网格、碰撞都来自 chunk 自带的瓦片池（newpal-rebirth 的 LMF 格式）
  if (LoadChunkMap(mapId)) {
    mapId_ = mapId;
    posX_ = std::min(std::max(gridX * cellW_, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
    posY_ = std::min(std::max(gridY * cellH_, 96.0f), std::max(96.0f, static_cast<float>(mapH_) - 4.0f));
    walkToActive_ = false;
    animFrame_ = 0;
    animMs_ = 0;
    RefreshLinkInside();
    // D43：落地第一帧不算「踏入」。出生格正好压在出口区域上时，先把它的 rid
    // 记为已锁存；否则一进图就被脚本立刻弹回上一张图（来回传送死循环）。
    lastRid_ = RegionRidAt(posX_, posY_);
    SDL_Log("mapscene: map loaded id=%d (chunk bg) %dx%d grid=(%.1f,%.1f) pos=(%.0f,%.0f)", mapId_,
            mapW_, mapH_, gridX, gridY, posX_, posY_);
    logCollisionFailClosed();
    return true;
  }
  // 老兜底：TSW 背景 + 名字配对（chunk 解不出时用）
  // 背景选择：MapTheme.gen.h 里能按名字确定的才切图；确定不了就保留上一张（同一片区域通常共用背景），
  // 只有第一张图（还没画过任何背景）才退回「背景序号 == 地图号」的老兜底。
  int idx = IndexByTheme(mapId);
  if (idx < 0) {
    if (mapTexture_ == nullptr) {
      idx = IndexByMapId(mapId);
      SDL_Log("mapscene: map id %d has no theme yet, first-load fallback idx=%d", mapId, idx);
    } else {
      idx = -1;
    }
  }
  if (idx < 0) {
    SDL_Log("mapscene: map id %d background unknown, keep previous", mapId);
    SetGridForMap(mapId);
    LoadSolidGrid(mapId);
    mapId_ = mapId;
    posX_ = std::min(std::max(gridX * cellW_, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
    posY_ = std::min(std::max(gridY * cellH_, 96.0f), std::max(96.0f, static_cast<float>(mapH_) - 4.0f));
    RefreshLinkInside();
    lastRid_ = RegionRidAt(posX_, posY_);   // D43：落地格先锁存
    logCollisionFailClosed();
    return true;
  }
  RgbaImage img;
  if (!mapTsw_.DecodeFrame(static_cast<size_t>(idx), 0, &img)) {
    SDL_Log("mapscene: map frame decode failed id=%d name=%s", mapId,
            mapTsw_.Records()[static_cast<size_t>(idx)].name.c_str());
    return false;
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  if (tex == nullptr) {
    SDL_Log("mapscene: map texture create failed: %s", SDL_GetError());
    return false;
  }
  if (mapTexture_ != nullptr) {
    SDL_DestroyTexture(mapTexture_);
  }
  mapTexture_ = tex;
  mapW_ = static_cast<int>(img.width);
  mapH_ = static_cast<int>(img.height);
  SetGridForMap(mapId);
  LoadSolidGrid(mapId);
  mapName_ = mapTsw_.Records()[static_cast<size_t>(idx)].name;
  mapId_ = mapId;
  posX_ = std::min(std::max(gridX * cellW_, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
  // 出生点靠近地图上缘时，角色精灵（约 96px 高，脚在 posY）会被裁掉上半身，这里留出精灵高度
  const float spawnMinY = 96.0f;
  posY_ = std::min(std::max(gridY * cellH_, spawnMinY),
                   std::max(spawnMinY, static_cast<float>(mapH_) - 4.0f));
  walkToActive_ = false;
  animFrame_ = 0;
  animMs_ = 0;
  RefreshLinkInside();
  lastRid_ = RegionRidAt(posX_, posY_);   // D43：落地格先锁存
  SDL_Log("mapscene: map loaded id=%d name=%s %dx%d grid=(%.1f,%.1f) pos=(%.0f,%.0f)", mapId_,
          mapName_.c_str(), mapW_, mapH_, gridX, gridY, posX_, posY_);
  logCollisionFailClosed();
  return true;
}

MapScene::Sheet MapScene::LoadSheetBySeq(SDL_Renderer* renderer, const TswFile& tsw, uint32_t seq,
                                         bool flip) {
  Sheet sheet;
  sheet.flip = flip;
  sheet.seq = seq;
  const int idx = tsw.IndexBySeq(seq);
  if (idx < 0) {
    SDL_Log("mapscene: char seq %u not found", seq);
    return sheet;
  }
  for (size_t f = 0; f < kWalkFrames; ++f) {
    RgbaImage img;
    if (!tsw.DecodeFrame(static_cast<size_t>(idx), f, &img)) {
      break;
    }
    SDL_Texture* tex = CreateTextureFromImage(renderer, img);
    if (tex == nullptr) {
      break;
    }
    if (sheet.frameW == 0) {
      sheet.frameW = static_cast<int>(img.width);
      sheet.frameH = static_cast<int>(img.height);
      // 算不透明包围盒（alpha > 8 才算），用于底部对齐
      int minX = sheet.frameW;
      int minY = sheet.frameH;
      int maxX = -1;
      int maxY = -1;
      for (int y = 0; y < sheet.frameH; ++y) {
        for (int x = 0; x < sheet.frameW; ++x) {
          const uint8_t a = img.pixels[(static_cast<size_t>(y) * sheet.frameW + x) * 4 + 3];
          if (a > 8) {
            if (x < minX) minX = x;
            if (y < minY) minY = y;
            if (x > maxX) maxX = x;
            if (y > maxY) maxY = y;
          }
        }
      }
      if (maxX >= 0) {
        sheet.bboxX = minX;
        sheet.bboxY = minY;
        sheet.bboxW = maxX - minX + 1;
        sheet.bboxH = maxY - minY + 1;
      } else {
        sheet.bboxW = sheet.frameW;
        sheet.bboxH = sheet.frameH;
      }
    }
    sheet.frames.push_back(tex);
  }
  SDL_Log("mapscene: sheet seq=%u frames=%zu %dx%d flip=%d", seq, sheet.frames.size(),
          sheet.frameW, sheet.frameH, flip ? 1 : 0);
  return sheet;
}

// 战斗精灵：元数据表来自 BattleSprites.gen.h（agent 实测：36=待机 40=攻击 59=头像）。
const tzh::CompiledBattleSprite* MapScene::SpriteMeta(int actor) const {
  if (charTsw_.Records().empty()) {
    return nullptr;
  }
  const tzh::CompiledBattleSprite* m = tzh::FindBattleSprite(actor);
  if (m == nullptr || (m->flags & tzh::kBsMissing)) {
    return nullptr;
  }
  return m;
}

// 按 seq 懒加载某一槽位的帧；失败返回 nullptr
const MapScene::Sheet* MapScene::BattleSheet(int seq) {
  if (seq < 0 || charTsw_.Records().empty()) {
    return nullptr;
  }
  auto it = battleSheets_.find(seq);
  if (it == battleSheets_.end()) {
    Sheet sh = LoadSheetBySeq(renderer_, charTsw_, static_cast<uint32_t>(seq), false);
    it = battleSheets_.emplace(seq, std::move(sh)).first;
  }
  return it->second.frames.empty() ? nullptr : &it->second;
}

// 画一只战斗精灵：待机用槽位 36、出手用 40，按 dx/pad_bottom 对齐（见 BattleSprites.gen.h）
bool MapScene::DrawBattleSprite(SDL_Renderer* renderer, int actor, float cx, float groundY,
                                bool attackPhase, float maxH, float maxW, float* outTop) {
  const tzh::CompiledBattleSprite* meta = SpriteMeta(actor);
  if (meta == nullptr) {
    // 这 10 只（22/24/29/43/44/223/224/225/226/227）在 all_char.tsw 里没有自己的条目，
    // 图挂在别的 actor 下。转指表的 seq 是源条目的 36/40 槽，所以 pad/dx 也必须用**源条目**的。
    const tzh::CompiledSpriteAlias* al = tzh::findSpriteAlias(actor);
    if (al == nullptr) {
      return false;
    }
    for (int i = 0; i < tzh::kCompiledBattleSpriteCount; ++i) {
      if (tzh::kCompiledBattleSprites[i].seq_idle == al->seqIdle) {
        meta = &tzh::kCompiledBattleSprites[i];
        break;
      }
    }
    if (meta == nullptr) {
      return false;
    }
    if (!battleSheets_.count(al->seqIdle)) {
      SDL_Log("battle: actor %d 无图，转指到 seq %d（源 actor %d）", actor, al->seqIdle,
              meta->actor);
    }
  }
  const Sheet* idle = BattleSheet(meta->seq_idle);
  const Sheet* atk = attackPhase ? BattleSheet(meta->seq_attack) : nullptr;
  const Sheet* sh = (atk != nullptr && !atk->frames.empty()) ? atk : idle;
  if (sh == nullptr || sh->frames.empty() || sh->frameW <= 0 || sh->frameH <= 0) {
    return false;
  }
  const bool isAtk = (sh == atk);
  const int padb = isAtk ? meta->attack_pad_bottom : meta->idle_pad_bottom;
  const int dx = isAtk ? meta->attack_dx : meta->idle_dx;
  const float visH = std::max(20.0f, static_cast<float>(sh->frameH - padb));
  const float sc = std::min(std::min(maxH / visH, maxW / static_cast<float>(sh->frameW)), 2.2f);
  const float w = static_cast<float>(sh->frameW) * sc;
  const float h = static_cast<float>(sh->frameH) * sc;
  const int frameMs = isAtk ? 100 : 180;   // 帧时长没有真值，按观赏性拍的（待机慢、出手快）
  const size_t fi = static_cast<size_t>(SDL_GetTicks() / frameMs) % sh->frames.size();
  SDL_FRect dst{cx - static_cast<float>(dx) * sc - w / 2.0f, groundY - visH * sc, w, h};
  // 超大 BOSS（如魔化師父 1024x768）缩放后顶部会跑出屏幕，把名字/血条挤没。
  // 这里给个下限：顶部至少留 34px 给名字，脚底允许略微下沉。
  constexpr float kMinTop = 34.0f;
  if (dst.y < kMinTop) {
    dst.y = kMinTop;
  }
  SDL_RenderTexture(renderer, sh->frames[fi], nullptr, &dst);
  if (outTop != nullptr) {
    *outTop = dst.y;
  }
  return true;
}

bool MapScene::LoadCharacter(SDL_Renderer* renderer, const std::string& gameDir) {
  const std::string path = FindFileCi(gameDir, "all_char.tsw");
  if (path.empty()) {
    SDL_Log("mapscene: all_char.tsw not found under %s", gameDir.c_str());
    return false;
  }
  if (!charTsw_.Load(path)) {
    SDL_Log("mapscene: char tsw load failed: %s", path.c_str());
    return false;
  }
  TswFile& tsw = charTsw_;
  npcSheets_.clear();
  battleSheets_.clear();
  charRecByName_.clear();
  for (size_t i = 0; i < tsw.Records().size(); ++i) {
    const std::string& nm = tsw.Records()[i].name;
    if (!nm.empty() && charRecByName_.find(nm) == charRecByName_.end()) {
      charRecByName_[nm] = static_cast<int>(i);
    }
  }
  SDL_Log("mapscene: char tsw loaded records=%zu", tsw.Records().size());
  // 一次性把图集里所有 59 号槽（120x220 立绘）的条目名打出来：
  // 图鉴立绘的映射必须以此为准（MonPortrait.gen.h 就是拿这份清单生成的）。
  {
    int n59 = 0;
    for (size_t i = 0; i < tsw.Records().size(); ++i) {
      const std::string& nm = tsw.Records()[i].name;
      if (nm.size() >= 4 && nm.compare(nm.size() - 4, 4, "--59") == 0) {
        SDL_Log("tsw59 %zu %s", i, nm.c_str());
        ++n59;
      }
    }
    SDL_Log("mapscene: tsw 59号槽条目 %d 个", n59);
  }
  // 方向贴图（逐张解码看过，别再猜）：
  //   67 = 正面朝下(S)   68 = 背面朝上(N)
  //   66 = 侧身朝右(E)   W = 66 镜像
  //   62 = 前右(SE)     61 = 前左(SW)
  //   64 = 背面偏右(NE) 63 = 背面偏左(NW)
  sheets_[MAPDIR_S] = LoadSheetBySeq(renderer, tsw, 67, false);
  sheets_[MAPDIR_N] = LoadSheetBySeq(renderer, tsw, 68, false);
  // seq 66 原图朝右（解码确认），所以 E 不镜像、W 才镜像。之前写反了。
  sheets_[MAPDIR_E] = LoadSheetBySeq(renderer, tsw, 66, false);
  sheets_[MAPDIR_W] = LoadSheetBySeq(renderer, tsw, 66, true);
  // 斜向：把 61/62、63/64 放大到 10 倍看过——61 脸朝右(SE)、62 脸朝左(SW)；
  // 背面同构：63 朝右(NE)、64 朝左(NW)。之前整体接反了。
  sheets_[MAPDIR_SE] = LoadSheetBySeq(renderer, tsw, 61, false);
  sheets_[MAPDIR_SW] = LoadSheetBySeq(renderer, tsw, 62, false);
  sheets_[MAPDIR_NE] = LoadSheetBySeq(renderer, tsw, 63, false);
  sheets_[MAPDIR_NW] = LoadSheetBySeq(renderer, tsw, 64, false);
  size_t loaded = 0;
  for (int d = 0; d < MAPDIR_COUNT; ++d) {
    if (!sheets_[d].frames.empty()) {
      ++loaded;
    }
  }
  SDL_Log("mapscene: char sheets loaded %zu/%d", loaded, MAPDIR_COUNT);
  return loaded > 0;
}


// ---- 符鬼（直接读原版 swdghost.dat，素材零转换）--------------------------------
// 1720 B = 5 条 × 344 B，每条 = 16 B SYSTEMTIME + 328 B cGHOST 对象。
// 字段偏移来自对 libSWD3E.so 的 cGHOST::load_ghost @0xeebec / save_ghost @0xeeb00
// 反汇编，见 tools/data/stats/ghost_probe/load_ghost.asm.md。
struct GhostLiveState {
  bool valid = false;
  int comprehension = 0;   // 悟性 0..100
  int satiety = 0;         // 饱食度 0..100
  int state = 0;           // 1..14
  int pseudoHour = 0;      // 伪小时（离线成长）
  int spirit = 0;          // 灵力（上限 500）
  int power = 0;           // 力量（上限 500）
  int soul = 0;            // 精魄
  int wisdom = 0;          // 智慧
  int agility = 0;         // 敏捷（上限 100）
  int magic[tzh::kGhostMagicSlots] = {0, 0, 0, 0};
};
GhostLiveState gGhostLive[tzh::kGhostRecordCount];
bool gGhostLoaded = false;

inline int RdU32(const unsigned char* p) {
  return static_cast<int>(static_cast<unsigned>(p[0]) | (static_cast<unsigned>(p[1]) << 8) |
                          (static_cast<unsigned>(p[2]) << 16) |
                          (static_cast<unsigned>(p[3]) << 24));
}

void LoadGhostDataFile(const std::string& gameDir) {
  if (gGhostLoaded) {
    return;
  }
  const std::string path = FindFileCi(gameDir, "swdghost.dat");
  if (path.empty()) {
    SDL_Log("ghost: swdghost.dat 没找到，符鬼页显示占位");
    gGhostLoaded = true;
    return;
  }
  std::vector<unsigned char> buf;
  {
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp != nullptr) {
      buf.resize(static_cast<size_t>(tzh::kGhostFileSize));
      const size_t got = std::fread(buf.data(), 1, buf.size(), fp);
      std::fclose(fp);
      buf.resize(got);
    }
  }
  if (buf.size() < static_cast<size_t>(tzh::kGhostFileSize)) {
    SDL_Log("ghost: swdghost.dat 读取失败或不足 %d 字节（实际 %zu）", tzh::kGhostFileSize,
            buf.size());
    gGhostLoaded = true;
    return;
  }
  for (int i = 0; i < tzh::kGhostRecordCount; ++i) {
    const unsigned char* obj = buf.data() + tzh::kGhostRecordStart[i] + 16;
    GhostLiveState& g = gGhostLive[i];
    g.valid = true;
    g.comprehension = RdU32(obj + tzh::kGObjComprehension);
    g.state = RdU32(obj + tzh::kGObjState);
    g.satiety = RdU32(obj + tzh::kGObjSatiety);
    g.pseudoHour = RdU32(obj + tzh::kGObjPseudoHour);
    g.spirit = RdU32(obj + tzh::kGObjSpirit);
    g.power = RdU32(obj + tzh::kGObjPower);
    g.soul = RdU32(obj + tzh::kGObjSoul);
    g.wisdom = RdU32(obj + tzh::kGObjWisdom);
    g.agility = RdU32(obj + tzh::kGObjAgility);
    for (int k = 0; k < tzh::kGhostMagicSlots; ++k) {
      g.magic[k] = RdU32(obj + tzh::kGObjMagic0 + k * 4);
    }
    SDL_Log("ghost: %s 悟性=%d 饱食=%d state=%d 力=%d 灵=%d 精=%d 智=%d 敏=%d 术=[%d,%d,%d,%d]",
            tzh::kGhostNames[i], g.comprehension, g.satiety, g.state, g.power, g.spirit, g.soul,
            g.wisdom, g.agility, g.magic[0], g.magic[1], g.magic[2], g.magic[3]);
  }
  gGhostLoaded = true;
  SDL_Log("ghost: swdghost.dat 载入 %d 条 (%s)", tzh::kGhostRecordCount, path.c_str());
}

void MapScene::LoadTitleArt() {
  // 原版位图已内嵌成 RGB565（TitleArt.gen.h），这里只负责上传纹理。
  auto upload = [&](const uint8_t* data, int w, int h) -> SDL_Texture* {
    SDL_Texture* tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGB565,
                                         SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex == nullptr) {
      SDL_Log("title: 建纹理失败 %dx%d（%s）", w, h, SDL_GetError());
      return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, data, w * 2);
    return tex;
  };
  titleBg_ = upload(tzh::kTitleBg, tzh::kTitleBgW, tzh::kTitleBgH);
  qiBg_ = upload(tzh::kQiBg, tzh::kQiBgW, tzh::kQiBgH);
  {
    const uint8_t* g[4] = {tzh::kQiGlow0, tzh::kQiGlow1, tzh::kQiGlow2, tzh::kQiGlow3};
    for (int i = 0; i < 4; ++i) {
      qiGlow_[i] = upload(g[i], tzh::kQiGlow0W, tzh::kQiGlow0H);
    }
  }
  const uint8_t* btns[5] = {tzh::kTitleBtn114, tzh::kTitleBtn115, tzh::kTitleBtn116,
                            tzh::kTitleBtn117, tzh::kTitleBtn118};
  for (int i = 0; i < 5; ++i) {
    titleBtn_[i] = upload(btns[i], tzh::kTitleBtn114W, tzh::kTitleBtn114H);
  }
  SDL_Log("title: 美术(内嵌) bg=%d btns=%d", titleBg_ != nullptr ? 1 : 0,
          (titleBtn_[0] != nullptr) + (titleBtn_[1] != nullptr) + (titleBtn_[2] != nullptr) +
              (titleBtn_[3] != nullptr) + (titleBtn_[4] != nullptr));
}

void MapScene::LoadGhostRaw() {
  if (ghostRawValid_) {
    return;
  }
  const std::string path = FindFileCi(gameDir_, "swdghost.dat");
  if (path.empty()) {
    return;
  }
  std::FILE* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return;
  }
  const size_t got = std::fread(ghostRaw_, 1, sizeof(ghostRaw_), fp);
  std::fclose(fp);
  ghostRawValid_ = (got == sizeof(ghostRaw_));
}

bool MapScene::Init(SDL_Renderer* renderer, const std::string& gameDir) {
  renderer_ = renderer;
  if (renderer == nullptr || gameDir.empty()) {
    return false;
  }
  // 战斗（敌人数量/种类/会心/伤害浮动）全用 std::rand()，但整个工程没有一处 srand。
  // 不播种的后果是「每次启动都是同一条固定序列」：实测连开 8 局普通战全是「1 只 冤魂」，
  // 玩家看到的随机其实是假的。这里播一次种（时间 + 启动毫秒，避免同秒重开重复）。
  static bool randSeeded = false;
  if (!randSeeded) {
    std::srand(static_cast<unsigned>(std::time(nullptr)) ^ SDL_GetTicks());
    randSeeded = true;
  }
  gameDir_ = gameDir;
  if (!LoadMapArchive(gameDir)) {
    return false;
  }
  LoadTitleArt();
  {
    const std::string sysPath = FindFileCi(gameDir, "all_sys.tsw");
    if (!sysPath.empty() && sysTsw_.Load(sysPath)) {
      SDL_Log("ui: all_sys.tsw 载入 %zu 条（PC 原版 UI 美术）", sysTsw_.Records().size());
    } else {
      SDL_Log("ui: all_sys.tsw 未找到，UI 仍用自绘");
    }
  }
  LoadGhostDataFile(gameDir);
  {
    // VM 需要 talk1..4.dat 所在目录（gameDir 与它们同级）
    vmReady_ = vm_.LoadAll(gameDir);
    SDL_Log("vm: talk 数据加载 %s（%s）", vmReady_ ? "成功" : "失败", gameDir.c_str());
  }
  LoadGhostRaw();
  savePath_ = GetAppFilesDir() + "/save.txt";
  // 角色图集要先载：NPC 贴图是从 charTsw_ 里按 seq 取的，先载地图会因为图集为空而跳过 NPC
  const bool charOk = LoadCharacter(renderer, gameDir);
  if (!charOk) {
    SDL_Log("mapscene: character sprites missing, map-only mode");
  }
  if (!LoadMapById(8, 40.0f, 15.0f)) {
    return false;
  }
  LoadLinks(gameDir);
  {
    const std::string itemPath = FindFileCi(gameDir, "all_item.tsw");
    if (!itemPath.empty() && itemTsw_.Load(itemPath)) {
      int n = 0;
      for (size_t i = 0; i < itemTsw_.Records().size(); ++i) {
        const std::string& nm = itemTsw_.Records()[i].name;
        if (!nm.empty() && itemRecByName_.find(nm) == itemRecByName_.end()) {
          itemRecByName_[nm] = static_cast<int>(i);
          ++n;
        }
      }
      SDL_Log("mapscene: item tsw loaded records=%zu index=%d", itemTsw_.Records().size(), n);
    } else {
      SDL_Log("mapscene: all_item.tsw 没找到，物品列表不显示图标");
    }
  }
  {
    // D03：all_magic.tsw（447 MB）只读 28 B 头 + TOC，之后按帧 seek；开机只做这一件事。
    const std::string magicPath = FindFileCi(gameDir, "all_magic.tsw");
    if (!magicPath.empty()) {
      if (!spellFx_.Load(magicPath)) {
        SDL_Log("mapscene: all_magic.tsw 加载失败，法术动画退化为立即结算：%s", magicPath.c_str());
      }
    } else {
      SDL_Log("mapscene: all_magic.tsw 没找到，法术动画退化为立即结算");
    }
  }
  LoadChineseFont(GetAppFilesDir());  // 中文位图字模（由 ArkTS 从 rawfile 拷到 files 目录）
  LoadZhPref();                       // 繁/简偏好（默认繁体）
  InitInventory();                     // 背包（真实物品表）
  // 主菜单的「奇术」页要能看到全表（否则地图上打开菜单永远是空的）
  allSpells_.clear();
  for (int lv = 1; lv <= 60; ++lv) {
    const tzh::LevelStat* st = tzh::findLevelStat(tzh::kCharChenJingchou, lv);
    if (st == nullptr || st->skillId == 0) {
      continue;
    }
    bool dup = false;
    for (int id : allSpells_) {
      if (id == st->skillId) {
        dup = true;
        break;
      }
    }
    if (!dup) {
      allSpells_.push_back(st->skillId);
    }
  }
  spellRows_.clear();
  for (int id : allSpells_) {
    if (tzh::Spell6ById(id) != nullptr) {
      spellRows_.push_back(id);
    }
  }
  SDL_Log("menu: 奇术全表 %zu 个（目录里能显示 %zu 个）", allSpells_.size(), spellRows_.size());
  // 主菜单「装备」页也要能显示：战斗外先把区块13 的四件装备解析出来（只填 id，不改战斗数值）
  {
    static const int kEff[4] = {3201, 3271, 3293, 3354};
    for (int i = 0; i < 4; ++i) {
      const tzh::CompiledItem* it = ItemByEffectId(kEff[i]);
      if (it == nullptr) {
        continue;
      }
      const int slot = SlotForItem(*it);
      if (slot >= 0) {
        equipIds_[slot] = it->id;
      }
    }
  }
  LoadSaveState();     // 存档最后加载：优先于上面的默认背包/装备
  {
    const std::string v5Path = savePath_ + ".v5";
    std::FILE* fp = std::fopen(v5Path.c_str(), "rb");
    if (fp != nullptr) {
      std::fclose(fp);
      hasSave_ = true;
    }
    SDL_Log("title: 存档存在=%d（%s）", hasSave_ ? 1 : 0, v5Path.c_str());
  }
  LoadNpcs(mapId_);    // 存档恢复过以后，当前图的 NPC 再补一遍
  posX_ = std::min(std::max(posX_, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
  posY_ = std::min(std::max(posY_, kTopMargin), std::max(kTopMargin, static_cast<float>(mapH_) - 4.0f));
  ready_ = true;
  SDL_Log("mapscene: ready map=%s (%dx%d) charPos=(%.0f,%.0f)", mapName_.c_str(), mapW_, mapH_,
          posX_, posY_);
  return true;
}

void MapScene::FingerToLogical(const SDL_TouchFingerEvent& t, float* lx, float* ly) {
  float wx = t.x;
  float wy = t.y;
  SDL_Window* window = SDL_GetRenderWindow(renderer_);
  if (window != nullptr) {
    int ww = 0;
    int wh = 0;
    SDL_GetWindowSize(window, &ww, &wh);
    wx = t.x * static_cast<float>(ww);
    wy = t.y * static_cast<float>(wh);
  }
  WindowToLogical(wx, wy, lx, ly);
}

void MapScene::WindowToLogical(float wx, float wy, float* lx, float* ly) const {
  if (renderer_ != nullptr && SDL_RenderCoordinatesFromWindow(renderer_, wx, wy, lx, ly)) {
    return;
  }
  *lx = wx;
  *ly = wy;
}

void MapScene::ComputeCamera(float* camX, float* camY) const {
  *camX = 0.0f;
  *camY = 0.0f;
  if (mapW_ > 0 && mapH_ > 0) {
    const float viewMapW = static_cast<float>(kViewW) / kMapScale;
    const float viewMapH = static_cast<float>(kViewH) / kMapScale;
    *camX = std::min(std::max(posX_ - viewMapW / 2.0f, 0.0f),
                     std::max(0.0f, static_cast<float>(mapW_) - viewMapW));
    *camY = std::min(std::max(posY_ - viewMapH / 2.0f, 0.0f),
                     std::max(0.0f, static_cast<float>(mapH_) - viewMapH));
  }
}

// Converts a logical-view point into map pixels and starts walking there.
// 点按：如果点在某个 NPC 附近（1.5 格内），直接跟他说话，而不是走过去
bool MapScene::TryTalkAtLogical(float lx, float ly) {
  if (fontTex_ == nullptr || npcs_.empty()) {
    return false;
  }
  float camX = 0.0f;
  float camY = 0.0f;
  ComputeCamera(&camX, &camY);
  const float mx = lx / kMapScale + camX;
  const float my = ly / kMapScale + camY;
  int best = -1;
  float bestD = 1.8f * 16.0f;
  for (size_t i = 0; i < npcs_.size(); ++i) {
    const float dx = npcs_[i].x - mx;
    const float dy = npcs_[i].y - my;
    const float d = std::sqrt(dx * dx + dy * dy);
    if (d < bestD) {
      bestD = d;
      best = static_cast<int>(i);
    }
  }
  if (best < 0) {
    return false;
  }
  // 主角得先走近（3 格内），否则只是把目标点设在他身上
  const float ddx = npcs_[best].x - posX_;
  const float ddy = npcs_[best].y - posY_;
  if (std::sqrt(ddx * ddx + ddy * ddy) > 3.0f * 16.0f) {
    return false;
  }
  talkRole_ = npcs_[best].role;
  // D43：脚本只读 NpcSprite.script（= MAPS.dat rec[7]）。不能拿 npcs_ 下标去查
  // kNpcTriggers：LoadNpcs 会跳过缺图集/立绘过大的记录，npcs_ 下标 != npcIndex。
  talkScript_ = npcs_[best].script;
  talkLines_.clear();
  if (NpcTalkLines(mapId_, talkRole_, &talkLines_) == 0) {
    talkLines_.push_back("script " + std::to_string(talkScript_));
  }
  talkLine_ = 0;
  RunNpcScript(talkScript_);
  SDL_Log("mapscene: talk(click) role=%d script=%d lines=%zu", talkRole_, talkScript_, talkLines_.size());
  return true;
}

// 跑一段 NPC 剧情脚本：把脚本里的旗标/变量同步进引擎状态。
// 台词由 VM 的 Talk 事件实时产出（Big5→UTF-8 后按顺序进 talkLines_）；
// 脚本不存在或一句台词都没产出时，调用方预先填好的静态表原样放回做兜底。
void MapScene::RunNpcScript(int scriptId) {
  if (!vmReady_ || scriptId <= 0) {
    return;
  }
  if (storyPaused_) {
    SDL_Log("vm: script=%d 还在等上一场战斗（script=%d），忽略本次触发", scriptId, storyScript_);
    return;
  }
  if (moviePaused_) {
    // 播片期间 VM 停在 0xC2 后面等片：这时若被 NPC/触发器重入，vm_.Reset() 会把
    // 整段剧情（包括片后要执行的 0xC4/0x89）丢掉。播片期间一律不接新脚本。
    SDL_Log("vm: script=%d 还在等过场电影（script=%d），忽略本次触发", scriptId, movieScript_);
    return;
  }
  storyScript_ = scriptId;
  storyPendingMap_ = -1;
  vm_.Reset();
  // 引擎 → VM：把当前旗标灌进去
  for (int i = 0; i < 8192; ++i) {
    vm_.SetFlag(i, FlagGet(i));
  }
  // 静态表先收起来：VM 的 Talk 事件直接写 talkLines_，一条都没有时再放回静态表
  const std::vector<std::string> staticLines = talkLines_;
  talkLines_.clear();
  talkLine_ = 0;
  PumpStory(scriptId);
  if (talkLines_.empty()) {
    talkLines_ = staticLines;
  }
}

// 事件泵：跑到需要外部动作（这里只有 Talk/换图/战斗会停下）为止。
// 0x58 BATTLE 是**可暂停**的：先把战前状态落地，开战，然后保留 VM 的 pc，
// 由 BattleEnd() -> ResumeStoryAfterBattle() 继续同一个脚本（不 Reset、不从头跑）。
void MapScene::PumpStory(int scriptId) {
  int talks = 0;
  int flagsOn = 0;
  int events = 0;
  // 事件泵：原版这些事件都要真正执行，之前只数 Talk、只记 ChangeMap，其余全丢（审计 D01）
  for (int guard = 0; guard < 8192; ++guard) {
    const StoryVm::Event ev = vm_.Step(scriptId);
    if (ev.kind == StoryVm::EventKind::End || ev.kind == StoryVm::EventKind::None ||
        ev.kind == StoryVm::EventKind::Error) {
      if (ev.kind == StoryVm::EventKind::Error) {
        SDL_Log("vm: script=%d 解码/跳转错误 pc=%d op=0x%X %s", scriptId, ev.pc, ev.op,
                ev.detail.c_str());
      }
      break;
    }
    ++events;
    switch (ev.kind) {
      case StoryVm::EventKind::Talk:
        ++talks;
        // Big5 原文 → UTF-8；多条按脚本顺序追加，沿用现有的 talkLine_/talkRole_ 显示
        AppendVmTalkLines(ev.text, &talkLines_);
        break;
      case StoryVm::EventKind::ChangeMap:
        // 换图：原版由脚本 0x1b 决定目标，不用 MapLinks.to（后者只有 25.7% 可信，审计 D42）
        storyPendingMap_ = ev.mapId;
        storyPendingX_ = static_cast<float>(ev.x);
        storyPendingY_ = static_cast<float>(ev.y);
        SDL_Log("vm: script=%d CHANGE_MAP -> map=%d (%d,%d)", scriptId, ev.mapId, ev.x, ev.y);
        break;
      case StoryVm::EventKind::Music:
        // 0x72 的 track 是名表下标 1..109（不是地图 id）；0x89 = 恢复场景 BGM（不是 Stop）。
        // 这里只改状态 + 排队，真正动 MusicPlayer 的是 Engine.cpp。
        if (ev.op == 0x89 || ev.value < 0) {
          RestoreSceneBgm();
        } else if (ev.value == 0) {
          StopAllBgm();
        } else {
          PlayScriptBgm(ev.value);
        }
        break;
      case StoryVm::EventKind::Sfx:
        SDL_Log("vm: script=%d SFX slot=%d", scriptId, ev.value);
        break;
      case StoryVm::EventKind::Anim: {
        // 0x60：播 .Ani（引擎已支持）
        const std::string name = ev.text;
        if (!name.empty()) {
          const std::string path = videoDir_ + name;
          if (ani_.Load(path)) {
            ani_.Play(0);
            SDL_Log("vm: script=%d ANI %s frames ok", scriptId, name.c_str());
          } else {
            SDL_Log("vm: script=%d ANI %s 载入失败", scriptId, name.c_str());
          }
        }
        break;
      }
      case StoryVm::EventKind::Movie: {
        // 0xC2：Bink 1 过场。实测 talk1-3 里 14 处 0xC2 **每一处后面都紧跟一条
        // 0xC4**（14/14），0xC4 是"电影同步点"：原版在这里挂起到片放完。
        // 若这里不阻塞，片后的 0x89（恢复 BGM）/0x72（换曲）会在片头就执行 ——
        // 脚本时序整个错位。这里用"暂停脚本 + Update 推进播放器"实现阻塞语义：
        // 主线程不卡死（还能按键跳过），但 VM 的 pc 停在 0xC4 之前不动。
        //
        // 开场脚本 100 的第一个事件就是它（talk1.dat 槽 100，文件偏移 0x8397：
        // C2 00 "op.BIK" 25 51），所以"新游戏 → op.BIK"不需要任何特判。
        flagsOn += FlushStoryFlags();   // 片后脚本要读的旗标先落地
        ApplyStoryPendingMap();
        const std::string name = ev.text;
        movieScript_ = vm_.CurrentScript();
        if (PlayMovie(name, true)) {
          moviePaused_ = true;
          SDL_Log("vm: script=%d MOVIE %s -> 脚本停住等片（C2@pc=%d）", scriptId,
                  name.c_str(), ev.pc);
          return;   // 保留 VM 状态：0xC4 及之后的语句留给片尾续跑
        }
        SDL_Log("vm: script=%d MOVIE %s 载入失败，跳过（不阻塞脚本）", scriptId,
                name.c_str());
        break;
      }
      case StoryVm::EventKind::Battle: {
        // 0x58：u16 sceneId（ev.value）。全量 54 条，全是剧情/Boss 战（D16）。
        SDL_Log("vm: script=%d BATTLE scene=%d（0x58；战斗结束后继续本脚本）", scriptId, ev.value);
        // 战前落地：脚本刚设的旗标必须先生效（战斗/后续脚本会读它）；
        // 若脚本在开战前刚换了图，也先换完再打，否则战斗背景/敌人和剧情对不上。
        flagsOn += FlushStoryFlags();
        ApplyStoryPendingMap();
        storyPaused_ = true;
        // 0xA1 CALLSCRIPT 是尾调用：currentScriptId_ 可能已经换成子脚本，
        // 存 current 而不是入参 scriptId，否则战后 Step(scriptId) 会从头重跑。
        storyScript_ = vm_.CurrentScript();
        BattleStartScene(ev.value);
        SDL_Log("vm: script=%d（当前 %d）暂停等战斗（events=%d talk=%d），战后从 pc 继续",
                scriptId, storyScript_, events, talks);
        return;   // 保留 VM 状态：不 Reset、不回写旗标、不执行后面的语句
      }
      case StoryVm::EventKind::Wait:
      case StoryVm::EventKind::MoveNpc:
      case StoryVm::EventKind::Party:
      default:
        break;
    }
  }
  flagsOn += FlushStoryFlags();
  ApplyStoryPendingMap();
  storyPaused_ = false;
  SDL_Log("vm: script=%d events=%d talk=%d flags_on=%d", scriptId, events, talks, flagsOn);
}

// VM → 引擎：写回旗标，返回「新点亮」的数量。
int MapScene::FlushStoryFlags() {
  int flagsOn = 0;
  for (int i = 0; i < 8192; ++i) {
    const bool on = vm_.Flag(i);
    if (on != FlagGet(i)) {
      FlagSet(i, on);
      if (on) ++flagsOn;
    }
  }
  return flagsOn;
}

// 执行脚本记下的 0x1B 换图（必须在旗标写回之后，避免 LoadMapById 读到旧旗标）。
void MapScene::ApplyStoryPendingMap() {
  if (storyPendingMap_ <= 0) {
    return;
  }
  const int mapId = storyPendingMap_;
  const float px = storyPendingX_;
  const float py = storyPendingY_;
  storyPendingMap_ = -1;
  // D42：0x1B 的 x/y 是格子坐标（实测 6026 city=3 x=85 y=18 落在 map3 rid2 出口旁 2 格；
  // 6014 city=24 x=3 y=20 落在 map24 rid1 出口旁）。LoadMapById 要的也是格子坐标，
  // 这里不能再除 cellW_/cellH_——旧代码会把「85 格」变成「5.3 格」，落点直接跑到地图左上角。
  const float gx = (px > 0.0f) ? px : 0.5f;
  const float gy = (py > 0.0f) ? py : 0.5f;
  if (LoadMapById(mapId, gx, gy)) {
    LoadNpcs(mapId_);
    SaveState();
    SDL_Log("vm: 换图完成 map=%d pos=(%.0f,%.0f)", mapId_, posX_, posY_);
  } else {
    SDL_Log("vm: 换图失败 map=%d", mapId);
  }
}

// BattleEnd() 里调用：从暂停点继续同一脚本（storyScript_ 与 vm_ 的 pc 都还在）。
void MapScene::ResumeStoryAfterBattle() {
  if (!storyPaused_) {
    return;
  }
  storyPaused_ = false;
  SDL_Log("vm: 战斗结束，继续 script=%d", storyScript_);
  PumpStory(storyScript_);
}

// ---------------------------------------------------------------------------
// 过场电影（.bik / Bink 1）
// ---------------------------------------------------------------------------

// 起播一个 .bik。非阻塞：真正的阻塞语义在 PumpStory 的 Movie 分支里（脚本暂停）。
bool MapScene::PlayMovie(const std::string& name, bool allowSkip) {
  if (name.empty()) {
    return false;
  }
  // 脚本里的名字大小写和磁盘不一致（实测 9/13 处：op.BIK / REALISE.BIK /
  // COMET.bik ...，磁盘是 OP.bik / realise.bik / COMET.bik），设备是大小写
  // 敏感的文件系统，所以必须走 FindFileCi —— 12 个 .bik 全部落在 videoDir_ 下。
  std::string path = FindFileCi(videoDir_, name);
  if (path.empty()) {
    // 退路：名字本身带路径 / 已经是绝对路径（脚本里没有这种写法，兜一下）
    FILE* probe = std::fopen((videoDir_ + name).c_str(), "rb");
    if (probe != nullptr) {
      std::fclose(probe);
      path = videoDir_ + name;
    }
  }
  if (path.empty()) {
    SDL_Log("movie: 找不到 %s（videoDir=%s）", name.c_str(), videoDir_.c_str());
    return false;
  }
  if (!bik_.Load(path)) {
    SDL_Log("movie: 载入失败 %s (%s)", path.c_str(), bik_.LastError());
    return false;
  }
  bik_.Play(0);
  movieAllowSkip_ = allowSkip;
  SDL_Log("movie: play %s (%d 帧 %dx%d @ %d/%d fps, audio=%d 不出声)", path.c_str(),
          bik_.FrameCount(), bik_.Width(), bik_.Height(), bik_.FpsNum(), bik_.FpsDen(),
          bik_.HasAudio() ? 1 : 0);
  return true;
}

// 片放完（或用户跳过）后从这里续跑：vm_ 的 pc 停在 0xC4，Step 会把这条 2 字节
// 空操作吃掉，然后接着执行 0x89/0x72 等片后语句。
void MapScene::ResumeStoryAfterMovie() {
  if (!moviePaused_) {
    return;
  }
  moviePaused_ = false;
  SDL_Log("vm: 过场结束，继续 script=%d", movieScript_);
  PumpStory(movieScript_);
}

// ---------------------------------------------------------------------------
// BGM 请求（原版 3 通道：1 场景 / 2 剧情 / 3 战斗）
// 证据与语义见 tools/data/stats/bgmfix_probe/music_events.md；数字全部来自
// MAPS.dat 段 2（528 条）与名表（109 条），见 MapMusic.gen.h 头注释。
// MapScene 不持有 MusicPlayer：这里只把脚本 0x72/0x89 翻译成请求。
// ---------------------------------------------------------------------------
bool MapScene::TakeBgmRequest(BgmRequest* out) {
  if (bgmRequests_.empty()) {
    return false;
  }
  if (out != nullptr) {
    *out = bgmRequests_.front();
  }
  bgmRequests_.erase(bgmRequests_.begin());
  return true;
}

// 0x72 A>0：A 是名表下标，直接 MusicFileForTrack(A)（不查地图表）。
// 77/78 是 Scar47/Scar48，不是 no-op（bgmfix_probe/REPORT.md §4.2）。
void MapScene::PlayScriptBgm(int trackId) {
  const char* file = MusicFileForTrack(trackId);
  if (trackId <= 0 || file == nullptr) {
    // 原版 sub_40D390(越界/0) 拿到的是段表字节，拼出的路径打不开 -> 静音
    SDL_Log("bgm: script track %d 不在名表 1..109 -> 静音", trackId);
    StopAllBgm();
    return;
  }
  bgmRequests_.push_back({BgmRequestKind::kPlayTrack, trackId});
  SDL_Log("bgm: script track %d -> %s", trackId, file);
}

// 0x72 三操作数全 0（实测 4 处）：静音；地图曲不销毁，0x89 还能 Resume。
void MapScene::StopAllBgm() {
  bgmRequests_.push_back({BgmRequestKind::kStopAll, 0});
  SDL_Log("bgm: stop all (keep map track for 0x89)");
}

// 0x89：把场景流重新推到前台。handler 0x4309E9 不重新注册文件，所以引擎侧
// 用 Pause/Resume 而不是 Stop/Play（续播与否属 UNKNOWN，但至少不必然从头）。
void MapScene::RestoreSceneBgm() {
  const int trackId = MapBgmTrackIdFor(mapId_);
  bgmRequests_.push_back({BgmRequestKind::kRestoreScene, trackId});
  SDL_Log("bgm: restore scene (map %d track %d)", mapId_, trackId);
}

bool MapScene::FindPathCells(int sx, int sy, int tx, int ty,
                             std::vector<std::pair<int, int>>* out) const {
  // 原版是 A*；这里用 BFS（单位代价下等价最优），8 方向 + 禁切角 + 只走可站格。
  if (out == nullptr) {
    return false;
  }
  out->clear();
  if (!CanStandCell(sx, sy) || !CanStandCell(tx, ty)) {
    return false;   // 原版 NewPath 第一步就查 FreeTile(目标)
  }
  if (sx == tx && sy == ty) {
    out->push_back({sx, sy});
    return true;
  }
  const int w = static_cast<int>(mapW_ / cellW_) + 2;
  const int h = static_cast<int>(mapH_ / cellH_) + 2;
  if (w <= 2 || h <= 2 || w > 4096 || h > 4096) {
    return false;
  }
  auto idx = [w](int x, int y) { return static_cast<size_t>(y) * static_cast<size_t>(w) + x; };
  std::vector<int> prev(w * h, -1);
  std::vector<unsigned char> seen(w * h, 0);
  std::vector<int> q;
  q.reserve(1024);
  q.push_back(sy * w + sx);
  seen[idx(sx, sy)] = 1;
  static const int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
  static const int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
  size_t head = 0;
  bool found = false;
  while (head < q.size() && !found) {
    const int cur = q[head++];
    const int cx = cur % w;
    const int cy = cur / w;
    for (int d = 0; d < 8; ++d) {
      const int nx = cx + kDx[d];
      const int ny = cy + kDy[d];
      if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
        continue;
      }
      if (!CanStandCell(nx, ny)) {
        continue;
      }
      if (d >= 4) {
        // 斜向：两侧正交格都必须可走（禁切角）
        if (!CanStandCell(cx + kDx[d], cy) || !CanStandCell(cx, cy + kDy[d])) {
          continue;
        }
      }
      if (seen[idx(nx, ny)]) {
        continue;
      }
      seen[idx(nx, ny)] = 1;
      prev[idx(nx, ny)] = cur;
      q.push_back(ny * w + nx);
      if (nx == tx && ny == ty) {
        found = true;
        break;
      }
    }
  }
  if (!found) {
    return false;
  }
  // 回溯
  std::vector<std::pair<int, int>> rev;
  int cur = ty * w + tx;
  while (cur >= 0) {
    rev.push_back({cur % w, cur / w});
    if (cur % w == sx && cur / w == sy) {
      break;
    }
    cur = prev[cur];
  }
  if (rev.empty() || rev.back().first != sx || rev.back().second != sy) {
    return false;
  }
  out->assign(rev.rbegin(), rev.rend());
  return true;
}

void MapScene::SetWalkTargetFromLogical(float lx, float ly) {
  float camX = 0.0f;
  float camY = 0.0f;
  ComputeCamera(&camX, &camY);
  float mx = lx / kMapScale + camX;
  float my = ly / kMapScale + camY;
  mx = std::min(std::max(mx, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
  my = std::min(std::max(my, kTopMargin), std::max(kTopMargin, static_cast<float>(mapH_) - 4.0f));
  // 目标格必须可走：原版 NewPath 第一步就是 FreeTile(目标)，实心就直接失败、一步不走。
  // 旧实现只夹地图矩形，于是玩家会一路顶到墙边、精灵贴在墙上。
  if (!CanStand(mx, my)) {
    SDL_Log("mapscene: walk target (%.0f,%.0f) 落在实心格/无碰撞网格，忽略（对齐 NewPath）", mx, my);
    walkToActive_ = false;
    return;
  }
  walkTargetX_ = mx;
  walkTargetY_ = my;
  walkToActive_ = true;
  // A*：能绕就绕（原版就是这样），绕不过去才退回直线
  const int scx = static_cast<int>(std::floor(posX_ / cellW_));
  const int scy = static_cast<int>(std::floor(posY_ / cellH_));
  const int tcx = static_cast<int>(std::floor(mx / cellW_));
  const int tcy = static_cast<int>(std::floor(my / cellH_));
  pathCells_.clear();
  pathIdx_ = 0;
  if (FindPathCells(scx, scy, tcx, tcy, &pathCells_) && pathCells_.size() > 1) {
    pathIdx_ = 1;
    walkTargetX_ = static_cast<float>(pathCells_[1].first) * cellW_ + cellW_ * 0.5f;
    walkTargetY_ = static_cast<float>(pathCells_[1].second) * cellH_ + cellH_ * 0.5f;
    SDL_Log("mapscene: walk to (%d,%d) 路径 %zu 格（A*）", tcx, tcy, pathCells_.size());
  } else {
    pathCells_.clear();
    SDL_Log("mapscene: walk to (%.0f,%.0f) 无路径，直线逼近", mx, my);
  }
}

void MapScene::TitleTap(float lx, float ly) {
  constexpr float kScale = 1.5f;
  constexpr float kOffX = 160.0f;
  static const float kCharX[4] = {156.0f, 269.0f, 376.0f, 478.0f};
  static const float kCharY = 350.0f;
  for (int i = 0; i < 4; ++i) {
    const float x0 = kOffX + (kCharX[i] - 40.0f) * kScale;
    const float y0 = (kCharY - 32.0f) * kScale;
    if (lx >= x0 && lx < x0 + 80.0f * kScale && ly >= y0 && ly < y0 + 64.0f * kScale) {
      titleSel_ = i;
      SDL_Log("title: 点击「%s」", i == 0 ? "起" : (i == 1 ? "承" : (i == 2 ? "轉" : "結")));
      TitleConfirm();
      return;
    }
  }
}

void MapScene::MenuTap(float lx, float ly) {
  constexpr int kTabX = 114;
  constexpr int kTabY0 = 140;
  constexpr int kTabStep = 52;
  // 左列页签
  if (lx >= kTabX - 12 && lx <= kTabX + 150) {
    const int idx = (static_cast<int>(ly) - kTabY0 + 8) / kTabStep;
    if (idx >= 0 && idx < 6) {
      menuTab_ = idx;
      menuScroll_ = 0;
      menuBook_ = false;
      if (menuTab_ == 5) {
        menuScroll_ = 2;   // 天書默认停在「記載」
      }
      SDL_Log("menu: 触摸页签 %d", menuTab_);
      return;
    }
  }
  // 内容区列表
  const float listX = 280.0f;
  const float listY = 164.0f;
  const float rowH = 32.0f;
  if (lx >= listX && lx <= listX + 560.0f && ly >= listY - 6.0f) {
    const int rows = MenuRowCount();
    const int first = std::max(0, std::min(menuScroll_, std::max(0, rows - 11)));
    const int row = first + static_cast<int>((ly - listY + 4.0f) / rowH);
    if (row >= 0 && row < rows) {
      menuScroll_ = row;
      SDL_Log("menu: 触摸选中第 %d 行（tab %d）", row, menuTab_);
      // 与 Enter 行为一致：物品页装备、天書页确认
      if (menuTab_ == 0) {
        const int idx = row;
        if (idx >= 0 && idx < tzh::kCompiledItemCount) {
          const tzh::CompiledItem& item = tzh::kCompiledItems[idx];
          if (EquipItem(item.id)) {
            menuMsg_ = std::string("已装备 ") + item.name;
          } else {
            menuMsg_ = std::string(item.name) + "：不是装备";
          }
          menuMsgMs_ = 2000;
        }
      } else if (menuTab_ == 5) {
        titleSel_ = 0;   // 复用 TitleConfirm 不适用，这里直接按键语义：
        menuOpen_ = menuOpen_;  // no-op，保持选中
        if (menuBook_) {
          menuBook_ = false;
          menuScroll_ = 0;
        } else if (row == 2) {
          menuBook_ = true;
          menuScroll_ = 0;
          SDL_Log("menu: 触摸「記載」-> 神魔異事錄");
        }
      }
      return;
    }
  }
}

void MapScene::TitleConfirm() {
  switch (titleSel_) {
    case 0: {   // 起 = 新开游戏
      std::memset(storyFlags_, 0, sizeof(storyFlags_));
      partyIds_.clear();
      InitInventory();
      titleActive_ = false;
      if (!LoadMapById(8, 12.0f, 22.0f)) {
        SDL_Log("title: 新游戏地图加载失败");
      }
      LoadNpcs(mapId_);
      SDL_Log("title: 起（新开游戏）-> map=%d pos=(%.0f,%.0f)", mapId_, posX_, posY_);
      RunNpcScript(100);
      break;
    }
    case 1:     // 承 = 读取档案
      if (!hasSave_) {
        return;
      }
      LoadSaveState();
      titleActive_ = false;
      if (LoadMapById(mapId_, posX_ / cellW_, posY_ / cellH_)) {
        LoadNpcs(mapId_);
      }
      SDL_Log("title: 承（读取档案）-> map=%d flags3701=%d", mapId_, FlagGet(3701) ? 1 : 0);
      break;
    case 2:     // 轉 = 游戏设定（原版这一屏的设定入口；本版暂未实装子界面）
      SDL_Log("title: 轉（游戏设定）——设定子界面未实装");
      break;
    default: {  // 結 = 离开
      SDL_Event quit{};
      quit.type = SDL_EVENT_QUIT;
      SDL_PushEvent(&quit);
      SDL_Log("title: 結（离开游戏）");
      break;
    }
  }
}


void MapScene::HandleEvent(const SDL_Event& event) {
  // 「起 承 轉 結」四字的命中区（与 TitleTap / 绘制用的坐标同一套）
  if (titleActive_ && (event.type == SDL_EVENT_MOUSE_MOTION ||
                       event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
    const float kScale = 1.5f;
    const float kOffX = 160.0f;
    const float charX[4] = {156.0f, 269.0f, 376.0f, 478.0f};
    const float charY = 350.0f;
    const float mx = (event.type == SDL_EVENT_MOUSE_MOTION) ? event.motion.x : event.button.x;
    const float my = (event.type == SDL_EVENT_MOUSE_MOTION) ? event.motion.y : event.button.y;
    titleHover_ = -1;
    for (int i = 0; i < 4; ++i) {
      const float x0 = kOffX + (charX[i] - 40.0f) * kScale;
      const float y0 = (charY - 32.0f) * kScale;
      if (mx >= x0 && mx < x0 + 80.0f * kScale && my >= y0 && my < y0 + 64.0f * kScale) {
        titleHover_ = i;
        break;
      }
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      TitleTap(mx, my);
    }
    return;
  }
  // 真机上 uitest/触摸都可能以鼠标事件到达；菜单同样要能点（审计 D52/D02）
  if (!titleActive_ && menuOpen_ && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    MenuTap(event.button.x, event.button.y);
    return;
  }
  if (titleActive_ && event.type == SDL_EVENT_KEY_DOWN) {
    switch (event.key.key) {
      case SDLK_UP:
      case SDLK_W:
        titleSel_ = (titleSel_ + kTitleButtonCount - 1) % kTitleButtonCount;
        break;
      case SDLK_DOWN:
      case SDLK_S:
        titleSel_ = (titleSel_ + 1) % kTitleButtonCount;
        break;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
      case SDLK_SPACE:
        TitleConfirm();
        break;
      default:
        break;
    }
    return;
  }
  if (bik_.IsPlaying()) {
    // 播片期间吞掉一切输入：只有"跳过"有意义（按键/点屏）。
    // 不能让 Esc/方向键落到地图逻辑，否则片头一按 Esc 就把剧情踢回标题。
    if (movieAllowSkip_ &&
        (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
      bik_.Stop();
      SDL_Log("movie: 用户跳过");
      ResumeStoryAfterMovie();   // 跳过后 Update 进不到收尾分支，这里直接续脚本
    }
    return;
  }
  if (ani_.IsPlaying() && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
    ani_.Stop();
    SDL_Log("mapscene: ani stopped by input");
    return;
  }
  if (BattleActive()) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      BattleHandleKey(event.key.key);
    }
    return;
  }
  switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
      const bool down = (event.type == SDL_EVENT_KEY_DOWN);
      if (down) {
        walkToActive_ = false;  // manual steering overrides tap-to-move
        // 对话选项是模态：必须放在所有按键之前，否则回车会被「开关菜单」抢走
        if (!talkChoices_.empty()) {
          if (event.key.key == SDLK_UP || event.key.key == SDLK_W) {
            talkChoiceSel_ = (talkChoiceSel_ + static_cast<int>(talkChoices_.size()) - 1) %
                             static_cast<int>(talkChoices_.size());
            SDL_Log("mapscene: choice sel=%d", talkChoiceSel_);
            break;
          }
          if (event.key.key == SDLK_DOWN || event.key.key == SDLK_S) {
            talkChoiceSel_ = (talkChoiceSel_ + 1) % static_cast<int>(talkChoices_.size());
            SDL_Log("mapscene: choice sel=%d", talkChoiceSel_);
            break;
          }
          if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER ||
              event.key.key == SDLK_SPACE) {
            SDL_Log("mapscene: choice picked %d -> %s", talkChoiceSel_,
                    talkChoices_[talkChoiceSel_].c_str());
            CloseChoices();
            break;
          }
        }
        // 原版键位：Enter 主选单、Esc 返回（关菜单）、R 跑步/走路、空格 确认
        if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
          if (menuOpen_ && menuTab_ == 5) {
            if (menuBook_) {
              menuBook_ = false;
              menuScroll_ = 0;
              SDL_Log("menu: 天書 ← 記載（返回系统页）");
              break;
            }
            switch (menuScroll_) {
              case 0:   // 存檔
                SaveState();
                menuMsg_ = zhHans_ ? "已存档" : "已存檔";
                menuMsgMs_ = 2000;
                SDL_Log("menu: 天書→存檔 save.txt");
                break;
              case 1:   // 讀取
                menuMsg_ = zhHans_ ? "读档：尚未实装（原版 5 槽位）" : "讀檔：尚未實作（原版 5 槽位）";
                menuMsgMs_ = 2500;
                SDL_Log("menu: 天書→讀取 未实装");
                break;
              case 2:   // 記載 → 神魔異事錄
                menuBook_ = true;
                menuScroll_ = 0;
                SDL_Log("menu: 天書→記載 神魔異事錄 rows=%d", tzh::kBestiaryRowCount);
                break;
              case 3:   // 設定
                ToggleZh();
                break;
              default:  // 離開
                menuOpen_ = false;
                SDL_Log("menu: 天書→離開");
                break;
            }
            break;
          }
          if (menuOpen_ && (menuTab_ == 3 || menuTab_ == 4 || menuTab_ == 6)) {
            // 煉妖/符鬼 目前是只读页：Enter 不关菜单，也不触发动作
            break;
          }
          if (menuOpen_ && menuTab_ == 0) {
            // 物品页：选中项如果是装备，直接穿上（同槽替换）
            const int row = menuScroll_;
            if (row >= 0 && row < tzh::kCompiledItemCount) {
              const tzh::CompiledItem& item = tzh::kCompiledItems[row];
              if (EquipItem(item.id)) {
                menuMsg_ = std::string("已装备 ") + item.name;
              } else {
                menuMsg_ = std::string(item.name) + "：不是装备，或陳靖仇不能使用";
              }
              menuMsgMs_ = 2000;
            }
            break;   // 不关菜单
          }
          menuOpen_ = !menuOpen_;
          menuScroll_ = 0;
          SDL_Log("mapscene: menu %s", menuOpen_ ? "open" : "close");
          break;
        }
        if (event.key.key == SDLK_ESCAPE) {
          if (menuOpen_) {
            menuOpen_ = false;
            SDL_Log("mapscene: menu close (esc)");
          } else {
            SDL_Log("mapscene: back (esc)");
          }
          break;
        }
        // 繁/简切换：Ctrl+T 随处可用；菜单打开时单按 T 也行（真机上组合键不好自动化）
        if (event.key.key == SDLK_T && ((event.key.mod & SDL_KMOD_CTRL) || menuOpen_)) {
          ToggleZh();
          break;
        }
        // B：进入普通战斗；N：BOSS 战（测试入口；正式遇敌以后接地图遇敌表）
        if (event.key.key == SDLK_B) {
          // 优先用「当前地图 → 场景」表（35 张图有实测/推断结果），否则随机一场
          const int n = tzh::EncounterSceneCount(mapId_);
          if (n > 0) {
            const int sceneId = tzh::EncounterSceneAt(mapId_, std::rand() % n);
            SDL_Log("battle: map %d 遇敌 -> scene %d（%d 个候选）", mapId_, sceneId, n);
            BattleStartScene(sceneId);
          } else {
            BattleStartScene(1 + std::rand() % 255);
          }
          break;
        }
        if (event.key.key == SDLK_N) {   // 最後決戰
          BattleStartScene(252);
          break;
        }
        if (event.key.key == SDLK_V) {   // 测试：轮播过场（.Ani 与 .bik 混排）
          // 故意混入 "op.BIK" / "demo.BIK"：验证 FindFileCi 的大小写兜底
          // （磁盘上是 OP.bik / Demo.bik，设备文件系统大小写敏感）
          static const char* kTestMovie[] = {"story01.Ani", "op.BIK",      "chap2-8.Ani",
                                             "COMET.bik",   "STORY-3.Ani", "demo.BIK"};
          const int n = static_cast<int>(sizeof(kTestMovie) / sizeof(kTestMovie[0]));
          const char* name = kTestMovie[aniTestIndex_ % n];
          aniTestIndex_ = (aniTestIndex_ + 1) % n;
          std::string lower(name);
          for (char& ch : lower) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
          }
          const bool isBink = lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".bik") == 0;
          if (isBink) {
            if (!PlayMovie(name, true)) {
              SDL_Log("mapscene: bik play failed %s（需要 entry/libs 里 5 个 FFmpeg .so）",
                      name);
            }
            break;
          }
          const std::string path = videoDir_ + name;
          if (ani_.Load(path)) {
            ani_.Play(0);
            SDL_Log("mapscene: ani play %s", name);
          } else {
            SDL_Log("mapscene: ani load failed %s", path.c_str());
          }
          break;
        }
        // K：跑一段剧情脚本做自检（默认 4002，可用 VM_TEST_SCRIPT 覆盖）
        if (event.key.key == SDLK_K) {
          // 自检：跑 4001..4040，统计产生了多少句对白 / 多少个旗标
          int totalTalk = 0, totalFlag = 0, totalMap = 0, ran = 0;
          for (int sid = 4001; sid <= 4040; ++sid) {
            vm_.Reset();
            for (int i = 0; i < 8192; ++i) vm_.SetFlag(i, FlagGet(i));
            int t = 0, f = 0, mp = 0;
            for (int g = 0; g < 2048; ++g) {
              const StoryVm::Event ev = vm_.Step(sid);
              if (ev.kind == StoryVm::EventKind::Talk) ++t;
              else if (ev.kind == StoryVm::EventKind::ChangeMap) ++mp;
              else if (ev.kind == StoryVm::EventKind::End || ev.kind == StoryVm::EventKind::Error ||
                       ev.kind == StoryVm::EventKind::None) break;
            }
            for (int i = 0; i < 8192; ++i) {
              const bool on = vm_.Flag(i);
              if (on != FlagGet(i)) { FlagSet(i, on); if (on) ++f; }
            }
            if (t > 0) { ++ran; totalTalk += t; }
            totalFlag += f; totalMap += mp;
          }
          SDL_Log("vm: 自检 4001..4040 有对白脚本=%d 对白句数=%d 旗标=%d 换图=%d", ran, totalTalk,
                  totalFlag, totalMap);
          break;
        }
        if (event.key.key == SDLK_R) {
          runMode_ = !runMode_;
          SDL_Log("mapscene: run mode %d", runMode_ ? 1 : 0);
          break;
        }
        // 主选单打开时：数字键 1..6 切页签
        if (menuOpen_ && (event.key.key == SDLK_DOWN || event.key.key == SDLK_S)) {
          const int rows = MenuRowCount();
          // 原来这里是 menuScroll_ + 8 < rows（留着 8 行缓冲），但天書页只有 5 行时
          // 条件恒假 → 光标完全动不了，進不了「記載」。改成逐行移动，到末行停住。
          if (menuScroll_ + 1 < rows) {
            ++menuScroll_;
          }
          break;
        }
        if (menuOpen_ && (event.key.key == SDLK_UP || event.key.key == SDLK_W)) {
          if (menuScroll_ > 0) {
            --menuScroll_;
          }
          break;
        }
        if (menuOpen_ && event.key.key >= SDLK_1 && event.key.key <= SDLK_6) {
          menuTab_ = event.key.key - SDLK_1;
          menuScroll_ = 0;
          menuBook_ = false;
          // 天書页默认停在「記載」上：进天書按一下 Enter 就是图鉴，
          // 不用再按两次下键（原版这里也是先给「記載」默认焦点）。
          if (menuTab_ == 5) {
            menuScroll_ = 2;
          }
          SDL_Log("mapscene: menu tab=%d", menuTab_);
          break;
        }
        // 调试：数字键 1..8 直接锁定朝向（1=S 2=N 3=E 4=W 5=SE 6=SW 7=NE 8=NW）
        if (event.key.key >= SDLK_1 && event.key.key <= SDLK_8) {
          static const int kDbgDir[8] = {MAPDIR_S, MAPDIR_N, MAPDIR_E, MAPDIR_W,
                                         MAPDIR_SE, MAPDIR_SW, MAPDIR_NE, MAPDIR_NW};
          dir_ = kDbgDir[event.key.key - SDLK_1];
          SDL_Log("mapscene: debug dir=%s", DirName(dir_));
          break;
        }
        if (event.key.key == SDLK_SPACE) {
          if (!talkLines_.empty()) {
            ++talkLine_;
            if (talkLine_ >= static_cast<int>(talkLines_.size())) {
              talkLines_.clear();
              talkLine_ = 0;
              talkRole_ = 0;
            }
            break;
          }
          // 找 3 格内最近的 NPC
          int bestIdx = -1;
          float bestD = 3.0f * 16.0f;
          for (size_t i = 0; i < npcs_.size(); ++i) {
            const float dx = npcs_[i].x - posX_;
            const float dy = npcs_[i].y - posY_;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < bestD) {
              bestD = d;
              bestIdx = static_cast<int>(i);
            }
          }
          if (bestIdx >= 0) {
            talkRole_ = npcs_[bestIdx].role;
            talkScript_ = npcs_[bestIdx].script;
            talkLines_.clear();
            if (NpcTalkLines(mapId_, talkRole_, &talkLines_) == 0) {
              talkLines_.push_back("script " + std::to_string(talkScript_) + " (no text)");
            }
            talkLine_ = 0;
            SDL_Log("mapscene: talk role=%d script=%d", talkRole_, talkScript_);
            // D43：键盘/确认键交互也必须真的跑脚本。script 从 NpcSprite 取，
            // 不用 npcs_ 下标查 kNpcTriggers（LoadNpcs 会跳过缺图集/大图，下标对不上）。
            RunNpcScript(talkScript_);
          } else {
            SDL_Log("mapscene: no npc nearby");
          }
          break;
        }
      }
      switch (event.key.key) {
        case SDLK_UP:
        case SDLK_W:
          keyUp_ = down;
          break;
        case SDLK_DOWN:
        case SDLK_S:
          keyDown_ = down;
          break;
        case SDLK_LEFT:
        case SDLK_A:
          keyLeft_ = down;
          break;
        case SDLK_RIGHT:
        case SDLK_D:
          keyRight_ = down;
          break;
        default:
          break;
      }
      break;
    }
    case SDL_EVENT_FINGER_DOWN: {
      float lx = 0.0f;
      float ly = 0.0f;
      FingerToLogical(event.tfinger, &lx, &ly);
      touchActive_ = true;
      touchId_ = event.tfinger.fingerID;
      touchAnchorX_ = lx;
      touchAnchorY_ = ly;
      touchVecX_ = 0.0f;
      touchVecY_ = 0.0f;
      SDL_Log("mapscene: touch down anchor=(%.0f,%.0f)", lx, ly);
      break;
    }
    case SDL_EVENT_FINGER_MOTION: {
      if (!touchActive_ || event.tfinger.fingerID != touchId_) {
        break;
      }
      walkToActive_ = false;  // active drag overrides tap-to-move
      float lx = 0.0f;
      float ly = 0.0f;
      FingerToLogical(event.tfinger, &lx, &ly);
      touchVecX_ = lx - touchAnchorX_;
      touchVecY_ = ly - touchAnchorY_;
      break;
    }
    case SDL_EVENT_FINGER_UP: {
      if (event.tfinger.fingerID != touchId_) {
        break;
      }
      const bool tap = std::sqrt(touchVecX_ * touchVecX_ + touchVecY_ * touchVecY_) < kTouchDeadzone;
      touchActive_ = false;
      touchVecX_ = 0.0f;
      touchVecY_ = 0.0f;
      if (tap) {
        if (titleActive_) {
          TitleTap(touchAnchorX_, touchAnchorY_);
          break;
        }
        if (menuOpen_) {
          MenuTap(touchAnchorX_, touchAnchorY_);
          break;
        }
        if (touchAnchorX_ > kViewW - 140.0f && touchAnchorY_ < 90.0f) {
          NextMap();
        } else {
          if (!TryTalkAtLogical(touchAnchorX_, touchAnchorY_)) {
            SetWalkTargetFromLogical(touchAnchorX_, touchAnchorY_);
          }
        }
      }
      SDL_Log("mapscene: touch up");
      break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
      if (event.button.button != SDL_BUTTON_LEFT || touchActive_) {
        break;
      }
      float lx = 0.0f;
      float ly = 0.0f;
      WindowToLogical(event.button.x, event.button.y, &lx, &ly);
      mouseActive_ = true;
      mouseAnchorX_ = lx;
      mouseAnchorY_ = ly;
      mouseVecX_ = 0.0f;
      mouseVecY_ = 0.0f;
      SDL_Log("mapscene: mouse down anchor=(%.0f,%.0f)", lx, ly);
      break;
    }
    case SDL_EVENT_MOUSE_MOTION: {
      if (!mouseActive_ || touchActive_) {
        break;
      }
      walkToActive_ = false;  // active drag overrides tap-to-move
      float lx = 0.0f;
      float ly = 0.0f;
      WindowToLogical(event.motion.x, event.motion.y, &lx, &ly);
      mouseVecX_ = lx - mouseAnchorX_;
      mouseVecY_ = ly - mouseAnchorY_;
      break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      if (event.button.button != SDL_BUTTON_LEFT) {
        break;
      }
      const bool tap = std::sqrt(mouseVecX_ * mouseVecX_ + mouseVecY_ * mouseVecY_) < kTouchDeadzone;
      mouseActive_ = false;
      mouseVecX_ = 0.0f;
      mouseVecY_ = 0.0f;
      if (tap) {
        if (mouseAnchorX_ > kViewW - 140.0f && mouseAnchorY_ < 90.0f) {
          NextMap();
        } else {
          if (!TryTalkAtLogical(mouseAnchorX_, mouseAnchorY_)) {
            SetWalkTargetFromLogical(mouseAnchorX_, mouseAnchorY_);
          }
        }
      }
      break;
    }
    default:
      break;
  }
}

int MapScene::ComputeInputDir(bool* moving, float* speedScale) const {
  *moving = false;
  *speedScale = 0.0f;
  if (touchActive_) {
    const float len = std::sqrt(touchVecX_ * touchVecX_ + touchVecY_ * touchVecY_);
    if (len >= kTouchDeadzone) {
      *moving = true;
      *speedScale = std::min(1.0f, (len - kTouchDeadzone) / (kTouchFullSpeed - kTouchDeadzone));
      return QuantizeDir(touchVecX_, touchVecY_);
    }
    return dir_;
  }
  if (mouseActive_) {
    const float len = std::sqrt(mouseVecX_ * mouseVecX_ + mouseVecY_ * mouseVecY_);
    if (len >= kTouchDeadzone) {
      *moving = true;
      *speedScale = std::min(1.0f, (len - kTouchDeadzone) / (kTouchFullSpeed - kTouchDeadzone));
      return QuantizeDir(mouseVecX_, mouseVecY_);
    }
    return dir_;
  }
  const float kx = (keyRight_ ? 1.0f : 0.0f) - (keyLeft_ ? 1.0f : 0.0f);
  const float ky = (keyDown_ ? 1.0f : 0.0f) - (keyUp_ ? 1.0f : 0.0f);
  if (kx != 0.0f || ky != 0.0f) {
    *moving = true;
    *speedScale = 1.0f;
    return QuantizeDir(kx, ky);
  }
  return dir_;
}

void MapScene::Update(uint32_t dtMs) {
  if (titleActive_) {
    return;
  }
  if (ani_.IsPlaying()) {
    ani_.Update(dtMs);
    return;
  }
  if (bik_.IsPlaying()) {
    bik_.Update(dtMs);
    if (!bik_.IsPlaying()) {
      // 片尾（或被跳过）：先 join 解码线程、关 ctx，再让脚本往下走 ——
      // 续跑的脚本可能立刻再放一部片，顺序反了会把新播放器关掉。
      bik_.Stop();
      ResumeStoryAfterMovie();
    }
    return;
  }
  if (BattleActive()) {
    for (size_t i = 0; i < floatNums_.size();) {
      floatNums_[i].lifeMs -= static_cast<int>(dtMs);
      floatNums_[i].y -= static_cast<float>(dtMs) * 0.028f;
      if (floatNums_[i].lifeMs <= 0) {
        floatNums_.erase(floatNums_.begin() + static_cast<long>(i));
      } else {
        ++i;
      }
    }
    if (battleTimerMs_ > 0) {
      battleTimerMs_ -= static_cast<int>(dtMs);
      if (battleTimerMs_ < 0) {
        battleTimerMs_ = 0;
      }
    }
    if (battlePhase_ == BT_SPELLFX) {
      // D03：演出期间不结算。播完才调 ResolveSpell()，与原版「特效播完才跳伤害」一致。
      spellFx_.Update(dtMs);
      if (!spellFx_.Active()) {
        const int spellId = pendingSpell_;
        const int target = pendingSpellTarget_;
        pendingSpell_ = -1;
        battlePhase_ = BT_ACTION;   // 给一个落脚点，下面失败分支会改 timer
        battleTimerMs_ = 900;
        if (!ResolveSpell(spellId, target)) {
          RefundSpellCost(spellId);   // 结算失败（如目标已死/已满）：把预扣的资源退回
          battleTimerMs_ = 700;
        }
        SDL_Log("battle: SPELLFX done spell=%d target=%d -> resolve %s", spellId, target,
                battlePhase_ == BT_ACTION ? "BT_ACTION" : "?");
      }
    } else if (battleTimerMs_ == 0) {
      if (battlePhase_ == BT_INTRO) {
        battlePhase_ = BT_COMMAND;
        cmdSel_ = 0;
      } else if (battlePhase_ == BT_ACTION) {
        if (battleEscaped_) {
          battlePhase_ = BT_OVER;
        } else {
          BattleEnemyTurn();
        }
      } else if (battlePhase_ == BT_RESULT) {
        battlePhase_ = BT_OVER;
      }
    }
    return;
  }
  if (fadeState_ == 1) {
    fade_ = std::min(1.0f, fade_ + static_cast<float>(dtMs) / kFadeMs);
    if (fade_ >= 1.0f) {
      LoadMapById(pendingMapId_, pendingGx_, pendingGy_);
      fadeState_ = 2;
    }
  } else if (fadeState_ == 2) {
    fade_ = std::max(0.0f, fade_ - static_cast<float>(dtMs) / kFadeMs);
    if (fade_ <= 0.0f) {
      fadeState_ = 0;
    }
  }
  // 调试：<files>/forcedir.txt 里写 0..7 可强制锁定朝向（0=S 1=N 2=E 3=W 4=SE 5=SW 6=NE 7=NW）
  forceDirTimer_ += static_cast<int>(dtMs);
  if (forceDirTimer_ >= 500) {
    forceDirTimer_ = 0;
    if (!savePath_.empty()) {
      const std::string fp = savePath_.substr(0, savePath_.find_last_of('/') + 1) + "forcedir.txt";
      FILE* ff = std::fopen(fp.c_str(), "r");
      if (ff != nullptr) {
        int v = -1;
        if (std::fscanf(ff, "%d", &v) == 1 && v >= 0 && v < MAPDIR_COUNT) {
          dir_ = v;
        }
        std::fclose(ff);
      }
    }
  }

  const float dt = static_cast<float>(dtMs) * 0.001f;
  bool moving = false;
  float speedScale = 0.0f;

  if (fadeState_ == 0 && !touchActive_ && !mouseActive_ && walkToActive_) {
    // Walk straight toward the tapped target; sprite dir stays 8-way.
    const float dx = walkTargetX_ - posX_;
    const float dy = walkTargetY_ - posY_;
    const float dist = std::sqrt(dx * dx + dy * dy);
    const float step = kWalkSpeed * dt;
    if (dist < 0.5f) {
      walkToActive_ = false;   // 已经在目标格
    } else {
      dir_ = QuantizeDir(dx, dy);
      moving = true;
      speedScale = 1.0f;
      // 最后一帧也只走 min(step, dist)，绝不直接 snap 到目标点——低帧率时一帧可能 >16px，
      // 直接赋值会跨过中间格（包括墙）。碰撞统一走 StepMove：目标格必须可走、>16px 切段、
      // 斜向要求两侧正交格可走，禁止从墙角挤过去（旧实现 X/Y 轴各自判定 = 允许切角）。
      const float move = std::min(step, dist);
      const float stepX = dx / dist * move;
      const float stepY = dy / dist * move;
      const float beforeX = posX_;
      const float beforeY = posY_;
      StepMove(stepX, stepY);
      const float leftX = walkTargetX_ - posX_;
      const float leftY = walkTargetY_ - posY_;
      if (std::sqrt(leftX * leftX + leftY * leftY) < 6.0f) {
        if (pathIdx_ > 0 && pathIdx_ < pathCells_.size()) {
          // 到路点：切下一个（最后一格就是终点）
          ++pathIdx_;
          if (pathIdx_ >= pathCells_.size()) {
            walkToActive_ = false;
            pathCells_.clear();
            pathIdx_ = 0;
          } else {
            walkTargetX_ = static_cast<float>(pathCells_[pathIdx_].first) * cellW_ + cellW_ * 0.5f;
            walkTargetY_ = static_cast<float>(pathCells_[pathIdx_].second) * cellH_ + cellH_ * 0.5f;
          }
        } else {
          walkToActive_ = false;   // 到达（StepMove 已经保证落点可走）
        }
      }
      // 两个方向都被挡住 = 走不过去：累计约 400ms 就放弃这次寻路，别一直顶着墙抖
      if (posX_ == beforeX && posY_ == beforeY) {
        blockedMs_ += dtMs;
        if (blockedMs_ >= 400) {
          blockedMs_ = 0;
          walkToActive_ = false;
          SDL_Log("mapscene: walk blocked at (%.0f,%.0f)", posX_, posY_);
        }
      } else {
        blockedMs_ = 0;
      }
    }
  } else if (fadeState_ == 0) {
    // Joystick drag / keyboard: move along the quantized 8-way direction.
    bool wantMove = false;
    const int inputDir = ComputeInputDir(&wantMove, &speedScale);
    if (wantMove && speedScale > 0.01f) {
      moving = true;
      dir_ = inputDir;
      float vx = 0.0f;
      float vy = 0.0f;
      DirVector(dir_, &vx, &vy);
      const float speedMul = runMode_ ? kRunMul : 1.0f;
      const float stepX = vx * kWalkSpeed * speedScale * speedMul * dt;
      const float stepY = vy * kWalkSpeed * speedScale * speedMul * dt;
      // 同点地走：StepMove 负责目标格校验、>16px 切段、8 邻域禁切角。
      StepMove(stepX, stepY);
    }
  }
  if (moving) {
    posX_ = std::min(std::max(posX_, 12.0f), std::max(12.0f, static_cast<float>(mapW_) - 12.0f));
    posY_ = std::min(std::max(posY_, kTopMargin), std::max(kTopMargin, static_cast<float>(mapH_) - 4.0f));
    animMs_ += dtMs;
    const uint32_t steps = animMs_ / kAnimFrameMs;
    if (steps > 0) {
      animFrame_ = (animFrame_ + steps) % kWalkFrames;
      animMs_ %= kAnimFrameMs;
    }
  } else {
    animMs_ = 0;
    animFrame_ = 0;
  }
  moving_ = moving;

  if (fadeState_ == 0) {
    // D43：移动结算之后判区域踩格（内部按 (mapId,rid) 锁存），再兜底 MapLinks。
    CheckTriggers();
    // 遇敌放在地图出口判定之后：走进出口格时先换图，不在出口格上开战。
    if (fadeState_ == 0 && !BattleActive() && MaybeEncounter()) {
      return;
    }
  }

  if (gateMs_ > 0) {
    gateMs_ = (gateMs_ > dtMs) ? (gateMs_ - dtMs) : 0;
  }
  if (zhToastMs_ > 0) {
    zhToastMs_ = (zhToastMs_ > dtMs) ? (zhToastMs_ - dtMs) : 0;
  menuMsgMs_ = (menuMsgMs_ > static_cast<int>(dtMs)) ? (menuMsgMs_ - static_cast<int>(dtMs)) : 0;
  }

  saveTimerMs_ += static_cast<int>(dtMs);
  if (saveTimerMs_ >= 5000) {
    saveTimerMs_ = 0;
    SaveState();
  }

  logTimerMs_ += dtMs;
  if (logTimerMs_ >= 3000) {
    logTimerMs_ = 0;
    SDL_Log("mapscene: pos=(%.0f,%.0f) dir=%s moving=%d walkTo=%d", posX_, posY_, DirName(dir_),
            moving_ ? 1 : 0, walkToActive_ ? 1 : 0);
  }
}

const MapScene::Sheet& MapScene::CurrentSheet() const {
  if (!sheets_[dir_].frames.empty()) {
    return sheets_[dir_];
  }
  for (int d = 0; d < MAPDIR_COUNT; ++d) {
    if (!sheets_[d].frames.empty()) {
      return sheets_[d];
    }
  }
  return sheets_[dir_];
}

// 物件遮挡。placements 的 y1 是深度基线：人物的脚在 y1 之上 → 人物在物件后面，需要被背景盖回去。
// 做法是从背景纹理把该物件的矩形原样再贴一次（物件图本来就是背景的像素级抠图，
// newpal 的注释也是这么说的），不依赖 objtab 的 RLE 解码。
// 安全性：只要有一个「脚在 y1 之下（在物件前面）」的人物落在物件矩形的水平范围内，就跳过这个物件，
// 宁可少遮一次，也不把人错误地盖掉。
void MapScene::DrawPlacementCovers(SDL_Renderer* renderer, float camX, float camY) {
  if (mapTexture_ == nullptr) {
    return;
  }
  for (int i = 0; i < tzh::kCompiledPlacementRangeCount; ++i) {
    const tzh::CompiledPlacementRange& rg = tzh::kCompiledPlacementRanges[i];
    if (rg.mapId != mapId_) {
      continue;
    }
    for (int k = 0; k < rg.count; ++k) {
      const tzh::CompiledPlacement& pl = tzh::kCompiledPlacements[rg.start + k];
      const float x0 = static_cast<float>(pl.x0);
      const float y0 = static_cast<float>(pl.y0);
      const float x1 = static_cast<float>(pl.x1);
      const float y1 = static_cast<float>(pl.y1);
      const float wpl = x1 - x0;
      const float hpl = y1 - y0;
      if (wpl <= 0.0f || hpl <= 0.0f) {
        continue;
      }
      // 物件矩形不在视口内就跳过
      const float viewMapW = static_cast<float>(kViewW) / kMapScale;
      const float viewMapH = static_cast<float>(kViewH) / kMapScale;
      if (x1 < camX || x0 > camX + viewMapW || y1 < camY || y0 > camY + viewMapH) {
        continue;
      }
      // 有人在物件前面（脚在 y1 之下）且水平落在矩形内 → 不遮这个物件
      bool someoneInFront = false;
      auto inFront = [&](float fx, float fy) {
        return fy >= y1 && fx + 16.0f > x0 && fx - 16.0f < x1;
      };
      if (inFront(posX_, posY_)) {
        someoneInFront = true;
      }
      for (const NpcSprite& n : npcs_) {
        if (someoneInFront) {
          break;
        }
        if (inFront(n.x, n.y)) {
          someoneInFront = true;
        }
      }
      if (someoneInFront) {
        continue;
      }
      SDL_FRect src{x0, y0, wpl, hpl};
      SDL_FRect dst{(x0 - camX) * kMapScale, (y0 - camY) * kMapScale, wpl * kMapScale,
                    hpl * kMapScale};
      SDL_RenderTexture(renderer, mapTexture_, &src, &dst);
    }
  }
}


// ===========================================================
// 战斗（A 战斗核心）
// 目前用占位数值：Dev 正在解 mon.dat 的怪物数值与角色属性表，
// 解出来后把 BattleStart 里的 makeEnemy 和 p*/pMax* 换成真实数据即可。
// ===========================================================
static const char* const kBattleCmds[] = {"攻击", "奇术", "物品", "防御", "逃跑", "法宝"};

static int BattleRand(int lo, int hi) {  // 闭区间
  if (hi <= lo) {
    return lo;
  }
  return lo + (std::rand() % (hi - lo + 1));
}

// D15：跨格计步 + 掷骰 + 按「野外场景表」随机挑一场。
// 只走「有野外场景绑定」的地图；只有剧情绑定（0x58）的图不随机开战——
// 例：黑山鎮只有 scene 14「黑山隋軍隊長」，那是 Boss，不是野怪。
bool MapScene::MaybeEncounter() {
  if (cellW_ <= 0.05f || cellH_ <= 0.05f) {
    return false;
  }
  const int gx = static_cast<int>(posX_ / cellW_);
  const int gy = static_cast<int>(posY_ / cellH_);
  if (encounterGridX_ < 0) {   // 刚载入地图/读档/换图：先对齐，不算步
    encounterGridX_ = gx;
    encounterGridY_ = gy;
    return false;
  }
  if (gx == encounterGridX_ && gy == encounterGridY_) {
    return false;
  }
  encounterGridX_ = gx;
  encounterGridY_ = gy;
  ++encounterSteps_;
  if (encounterCooldown_ > 0) {
    --encounterCooldown_;
    return false;
  }
  const int n = tzh::EncounterFieldSceneCount(mapId_);
  if (n <= 0) {
    return false;   // 这张图没有野外场景绑定（或不遇敌），走路不会开战
  }
  // 原版：rate <= r250n(100) 才打。这里 rate 是工程参数 5，见文件头 UNKNOWN。
  if (BattleRand(1, 100) > kEncounterChancePercent) {
    return false;
  }
  const int idx = BattleRand(0, n - 1);
  const int sceneId = tzh::EncounterFieldSceneAt(mapId_, idx);
  if (sceneId <= 0) {
    return false;
  }
  ++encounterBattles_;
  SDL_Log("encounter: map=%d grid=(%d,%d) steps=%d cooldown=%d -> scene %d（%d/%d 候选；本局第 %d 场）",
          mapId_, gx, gy, encounterSteps_, encounterCooldown_, sceneId, idx + 1, n,
          encounterBattles_);
  BattleStartScene(sceneId);
  return true;
}

void MapScene::BattleAddFloat(float x, float y, int val, bool crit, bool onEnemy) {
  FloatNum f;
  f.x = x;
  f.y = y;
  f.val = val;
  f.lifeMs = 1100;
  f.crit = crit;
  f.onEnemy = onEnemy;
  floatNums_.push_back(f);
}

void MapScene::BattlePushMsg(const std::string& s) {
  battleMsg_ = s;
  battleLog_.push_back(s);
  while (battleLog_.size() > 4) {
    battleLog_.erase(battleLog_.begin());
  }
  SDL_Log("battle: %s", s.c_str());
}

const tzh::CompiledItem* MapScene::ItemByEffectId(int effectId) const {
  for (int i = 0; i < tzh::kCompiledItemCount; ++i) {
    if (tzh::kCompiledItems[i].effectId == effectId) {
      return &tzh::kCompiledItems[i];
    }
  }
  return nullptr;
}

// 初始背包 = MAPS.dat 区块 5（实测 5 组「效果 id + 数量」）：
//   羅勒草×4 解病萬靈丹×2 符紙鶴×2 煉妖壺×1 神魔異事錄×1
void MapScene::InitInventory() {
  inv_.clear();
  static const int kEffIds[] = {3001, 3025, 3045, 3105, 3091};
  static const int kCounts[] = {4, 2, 2, 1, 1};
  for (int i = 0; i < 5; ++i) {
    const tzh::CompiledItem* it = ItemByEffectId(kEffIds[i]);
    if (it == nullptr) {
      SDL_Log("battle: 初始背包 id %d 在物品表里找不到", kEffIds[i]);
      continue;
    }
    inv_.push_back({it->id, kCounts[i]});
  }
  SDL_Log("battle: inventory %zu 种（区块5 初始背包）", inv_.size());
  // 生成表自检：字段顺序一旦错位，这里第一时间报出来（羅勒草 必须是 生命+300 / 价 35）
  if (const tzh::CompiledItem* chk = tzh::ItemByName("羅勒草")) {
    if (chk->healHp != 300 || chk->price != 35) {
      SDL_Log("battle: 物品表字段错位！羅勒草 healHp=%d price=%d（应为 300 / 35）", chk->healHp,
              chk->price);
    }
  }
}

const char* MapScene::StatusName(int type) {
  switch (type) {
    case tzh::ST_SLEEP: return "昏睡";
    case tzh::ST_BIND: return "定身";
    case tzh::ST_PETRIFY: return "石化";
    case tzh::ST_BLIND: return "盲目";
    case tzh::ST_SEAL: return "封魔";
    case tzh::ST_CONFUSE: return "失智";
    case tzh::ST_POISON: return "中毒";
    case tzh::ST_PLAGUE: return "瘟疫";
    case tzh::ST_FREEZE: return "凍結";
    case tzh::ST_GHOST: return "鬼降";
    case tzh::ST_DEGRADE: return "退化";
    case tzh::ST_SHOCK: return "電解";
    case tzh::ST_BURN: return "炎灼";
    case tzh::ST_WEAK: return "虛弱";
    default: return "?";
  }
}

void MapScene::ApplyStatus(std::vector<BattleEnemy::St>* list, int type, int turns) {
  if (list == nullptr || type == 0) {
    return;
  }
  for (auto& st : *list) {
    if (st.type == type) {
      st.turns = std::max(st.turns, turns);   // 同类只刷新持续时间
      return;
    }
  }
  if (list->size() < 4) {
    list->push_back({type, turns});
  }
}

bool MapScene::HasStatus(const std::vector<BattleEnemy::St>& list, int type) {
  for (const auto& st : list) {
    if (st.type == type && st.turns > 0) {
      return true;
    }
  }
  return false;
}

// 回合结束：所有状态 -1，回传本回合中毒/瘟疫类造成的伤害（按最大生命 5%/回合）
int MapScene::TickStatus(std::vector<BattleEnemy::St>* list) {
  int dot = 0;
  for (size_t i = 0; i < list->size();) {
    auto& st = (*list)[i];
    if (st.type == tzh::ST_POISON || st.type == tzh::ST_PLAGUE) {
      dot += 1;   // 具体数值由调用方按 maxHp 折算
    }
    if (st.turns > 0) {
      --st.turns;
    }
    if (st.turns <= 0) {
      list->erase(list->begin() + static_cast<long>(i));
    } else {
      ++i;
    }
  }
  return dot;
}

void MapScene::ClearStatusByKind(std::vector<BattleEnemy::St>* list, bool onlyBad) {
  (void)onlyBad;   // 目前全部状态都当负面处理
  if (list != nullptr) {
    list->clear();
  }
}

// 玩家对单个敌人造成一次伤害（普攻/连击/群攻共用）
void MapScene::ApplyPlayerHit(BattleEnemy& e, int dmg, bool crit) {
  if (!e.alive) {
    return;
  }
  e.hp -= dmg;
  BattleAddFloat(e.hx, e.hy - 130.0f, dmg, crit, true);
  char buf[128];
  std::snprintf(buf, sizeof(buf), "攻击 %s%s 造成 %d 伤害", e.name.c_str(),
                crit ? "（会心）" : "", dmg);
  BattlePushMsg(buf);
  if (e.hp <= 0) {
    e.hp = 0;
    e.alive = false;
    BattlePushMsg(e.name + " 被击败");
  }
}

// 法宝：27 件里引擎目前实现 7 类效果，其余显示「未实装」
void MapScene::OpenTreasureMenu() {
  treasureSel_ = 0;
  battlePhase_ = BT_TREASURE;
  SDL_Log("battle: treasure menu %d 件", tzh::kCompiledTreasureCount);
}

bool MapScene::UseTreasure(int idx) {
  if (idx < 0 || idx >= tzh::kCompiledTreasureCount) {
    return false;
  }
  const tzh::CompiledTreasure& t = tzh::kCompiledTreasures[idx];
  const char* label = t.cmd[0] != 0 ? t.cmd : t.name;
  // 消耗（TC_MP = 體力，TC_SP = 靈力）
  int* pool = (t.costKind == tzh::TC_SP) ? &pSp_ : (t.costKind == tzh::TC_MP) ? &pMp_ : nullptr;
  if (pool != nullptr && *pool < t.cost) {
    char b[128];
    std::snprintf(b, sizeof(b), "%s 不足（%s 需要 %d）", t.costKind == tzh::TC_SP ? "靈力" : "體力",
                  label, t.cost);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }
  switch (t.effect) {
    case tzh::TE_INVINCIBLE:
      invincibleTurns_ = t.turns > 0 ? t.turns : 10;
      BattlePushMsg(std::string(label) + "：暂时不受任何伤害");
      break;
    case tzh::TE_RESTORE_SP: {
      const int pct = t.valueMin > 0 ? t.valueMin : 10;
      const int gain = pMaxSp_ * pct / 100;
      const int before = pSp_;
      pSp_ = std::min(pMaxSp_, pSp_ + gain);
      char b[128];
      std::snprintf(b, sizeof(b), "%s：回复靈力 %d", label, pSp_ - before);
      BattlePushMsg(b);
      break;
    }
    case tzh::TE_AOE:
      aoeNext_ = 1;
      BattlePushMsg(std::string(label) + "：下一次普攻将攻击全体");
      break;
    case tzh::TE_COMBO:
      comboNext_ = 1;
      BattlePushMsg(std::string(label) + "：下一次普攻连击两次");
      break;
    case tzh::TE_CHARGE: {
      chargeMul_ = std::max(2, t.valueMin > 0 ? t.valueMin : 2);
      char b[128];
      std::snprintf(b, sizeof(b), "%s：下一次普攻伤害 ×%d", label, chargeMul_);
      BattlePushMsg(b);
      break;
    }
    case tzh::TE_COUNTER:
      counterPct_ = t.valueMin > 0 ? t.valueMin : 20;
      BattlePushMsg(std::string(label) + "：受伤时反弹一部分伤害");
      break;
    case tzh::TE_THROW: {
      int tgt = -1;
      for (size_t i = 0; i < enemies_.size(); ++i) {
        if (enemies_[i].alive) {
          tgt = static_cast<int>(i);
          break;
        }
      }
      if (tgt < 0) {
        return false;
      }
      BattleEnemy& e = enemies_[tgt];
      const int dmg = std::max(1, pAtk_ * 2 - e.def);
      e.hp -= dmg;
      BattleAddFloat(e.hx, e.hy - 130.0f, dmg, false, true);
      char b[160];
      std::snprintf(b, sizeof(b), "%s 命中 %s 造成 %d 伤害", label, e.name.c_str(), dmg);
      BattlePushMsg(b);
      if (e.hp <= 0) {
        e.hp = 0;
        e.alive = false;
        BattlePushMsg(e.name + " 被击败");
      }
      break;
    }
    default: {
      char b[160];
      std::snprintf(b, sizeof(b), "%s：这件法宝的效果还没实装（%d）", t.name, t.effect);
      BattlePushMsg(b);
      battlePhase_ = BT_ACTION;
      battleTimerMs_ = 700;
      return false;
    }
  }
  if (pool != nullptr) {
    *pool -= t.cost;
  }
  battlePhase_ = BT_ACTION;
  battleTimerMs_ = 900;
  return true;
}

// 奇术列表：只列 level.dat 里当前等级已习得的仙术（6xxx），数据来自 SpellCatalog.gen.h
void MapScene::OpenSpellMenu() {
  if (learnedSpells_.empty()) {
    BattlePushMsg("还没学会任何奇术");
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return;
  }
  spellSel_ = 0;
  battlePhase_ = BT_SPELL;
  SDL_Log("battle: spell menu %zu 个（Lv%d）", learnedSpells_.size(), playerLevel_);
}

namespace {
// 法术打谁：伤害类必然打敌；状态类沿用原 CastSpell 的文本判据（没有字段，只有说明文字）。
bool SpellTargetsEnemy(const tzh::CompiledSpell& sp) {
  if (sp.kind == tzh::SK_DAMAGE) return true;
  if (sp.kind != tzh::SK_STATUS || sp.status == 0) return false;
  return std::strstr(sp.text, "使敵人") != nullptr ||
         std::strstr(sp.text, "造成單人") != nullptr ||
         std::strstr(sp.text, "造成全體") != nullptr;
}
}  // namespace

// 玩家选中的法术：先做资源/目标校验并**扣资源**，然后进 BT_SPELLFX 播动画。
// 真正的伤害/治疗/状态结算搬到 ResolveSpell()，由 Update() 在动画播完后调用。
// 没有动画映射（6069 土地神念法）或 all_magic.tsw 缺失时，退回原来的同帧结算。
bool MapScene::CastSpell(int spellId) {
  const tzh::CompiledSpell* sp = tzh::Spell6ById(spellId);
  if (sp == nullptr) {
    return false;
  }
  const char* label = sp->name[0] != 0 ? sp->name : sp->text;
  // 资源检查（SC_SPIRIT=靈力 / SC_MP=體力）
  int* pool = nullptr;
  const char* poolName = nullptr;
  if (sp->costKind == tzh::SC_SPIRIT) {
    pool = &pSp_;
    poolName = "靈力";
  } else if (sp->costKind == tzh::SC_MP) {
    pool = &pMp_;
    poolName = "體力";
  }
  if (pool != nullptr && *pool < sp->cost) {
    char b[128];
    std::snprintf(b, sizeof(b), "%s 不足（需要 %d）", poolName, sp->cost);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }
  // 单体伤害先把目标修正到第一个存活敌人（与原逻辑一致，只是提前到扣资源之前）
  if (sp->kind == tzh::SK_DAMAGE && sp->target == tzh::ST_SINGLE &&
      (targetSel_ < 0 || targetSel_ >= static_cast<int>(enemies_.size()) ||
       !enemies_[targetSel_].alive)) {
    targetSel_ = 0;
    for (size_t i = 0; i < enemies_.size(); ++i) {
      if (enemies_[i].alive) {
        targetSel_ = static_cast<int>(i);
        break;
      }
    }
  }
  // 施法即消耗（原版扣蓝在演出前）。结算失败（目标已死/已满等）由 RefundSpellCost() 退回。
  if (pool != nullptr) {
    *pool -= sp->cost;
  }
  pendingSpell_ = spellId;
  pendingSpellTarget_ = targetSel_;
  // 动画画布中心：敌方效果对准目标脚下，增益/治疗/解状态对准玩家。
  pendingSpellX_ = 175.0f;
  pendingSpellY_ = 430.0f;
  if (SpellTargetsEnemy(*sp) && targetSel_ >= 0 &&
      targetSel_ < static_cast<int>(enemies_.size())) {
    pendingSpellX_ = enemies_[targetSel_].hx;
    pendingSpellY_ = enemies_[targetSel_].hy;
  }
  if (PlaySpellFx(spellId)) {
    battlePhase_ = BT_SPELLFX;
    battleTimerMs_ = 0;
    char b[160];
    std::snprintf(b, sizeof(b), "%s！", label);
    BattlePushMsg(b);
    SDL_Log("battle: SPELLFX spell=%d（%s）enter BT_SPELLFX seq=%d center=(%.0f,%.0f)",
            spellId, label, spellFx_.CurrentSeq(), pendingSpellX_, pendingSpellY_);
    return true;
  }
  const bool ok = ResolveSpell(spellId, targetSel_);
  if (!ok) {
    RefundSpellCost(spellId);
  }
  return ok;
}

// 法术结算（原 CastSpell 的 effect 分支原样搬过来）。调用前提：资源已扣、动画已播完。
bool MapScene::ResolveSpell(int spellId, int targetSel) {
  const tzh::CompiledSpell* sp = tzh::Spell6ById(spellId);
  if (sp == nullptr) {
    return false;
  }
  const char* label = sp->name[0] != 0 ? sp->name : sp->text;
  // 用施法时记下的目标（演出期间不再读输入，但显式赋值避免两处状态漂移）。
  targetSel_ = targetSel;
  if (sp->kind == tzh::SK_DAMAGE) {
    if (sp->target == tzh::ST_SINGLE && (targetSel_ < 0 ||
        targetSel_ >= static_cast<int>(enemies_.size()) || !enemies_[targetSel_].alive)) {
      targetSel_ = 0;
      for (size_t i = 0; i < enemies_.size(); ++i) {
        if (enemies_[i].alive) {
          targetSel_ = static_cast<int>(i);
          break;
        }
      }
    }
    int hits = 0;
    for (size_t i = 0; i < enemies_.size(); ++i) {
      BattleEnemy& e = enemies_[i];
      if (!e.alive) {
        continue;
      }
      if (sp->target == tzh::ST_SINGLE && static_cast<int>(i) != targetSel_) {
        continue;
      }
      int dmg = sp->value + BattleRand(-8, 8);
      if (dmg < 1) dmg = 1;
      e.hp -= dmg;
      BattleAddFloat(e.hx, e.hy - 130.0f, dmg, false, true);
      char b[160];
      std::snprintf(b, sizeof(b), "%s 命中 %s 造成 %d 伤害", label, e.name.c_str(), dmg);
      BattlePushMsg(b);
      if (e.hp <= 0) {
        e.hp = 0;
        e.alive = false;
        BattlePushMsg(e.name + " 被击败");
      }
      ++hits;
      if (sp->target == tzh::ST_SINGLE) {
        break;
      }
    }
    if (hits == 0) {
      return false;
    }
  } else if (sp->kind == tzh::SK_HEAL_HP || sp->kind == tzh::SK_HEAL_MP || sp->kind == tzh::SK_HEAL_SP) {
    int* cur = (sp->kind == tzh::SK_HEAL_HP) ? &pHp_ : (sp->kind == tzh::SK_HEAL_MP) ? &pMp_ : &pSp_;
    const int maxV = (sp->kind == tzh::SK_HEAL_HP) ? pMaxHp_ : (sp->kind == tzh::SK_HEAL_MP) ? pMaxMp_ : pMaxSp_;
    if (*cur >= maxV) {
      BattlePushMsg("已经是满的，用不上");
      battlePhase_ = BT_ACTION;
      battleTimerMs_ = 700;
      return false;
    }
    const int before = *cur;
    *cur = std::min(maxV, *cur + sp->value);
    char b[160];
    std::snprintf(b, sizeof(b), "%s 回复 %d", label, *cur - before);
    BattlePushMsg(b);
  } else if (sp->status != 0) {
    // 状态类：文本里带「使敵人」「造成…狀態」的按敌方算，其余当增益（暂未实装）
    const bool onEnemy = (std::strstr(sp->text, "使敵人") != nullptr) ||
                         (std::strstr(sp->text, "造成單人") != nullptr && sp->kind == tzh::SK_STATUS) ||
                         (std::strstr(sp->text, "造成全體") != nullptr && sp->kind == tzh::SK_STATUS);
    const int turns = sp->turns > 0 ? sp->turns : 4;
    if (onEnemy) {
      int hit = 0;
      for (size_t i = 0; i < enemies_.size(); ++i) {
        BattleEnemy& e = enemies_[i];
        if (!e.alive) {
          continue;
        }
        if (sp->target == tzh::ST_SINGLE && static_cast<int>(i) != targetSel_) {
          continue;
        }
        ApplyStatus(&e.status, sp->status, turns);
        char b[160];
        std::snprintf(b, sizeof(b), "%s：%s 陷入%s（%d 回合）", label, e.name.c_str(),
                      StatusName(sp->status), turns);
        BattlePushMsg(b);
        ++hit;
        if (sp->target == tzh::ST_SINGLE) {
          break;
        }
      }
      if (hit == 0) {
        return false;
      }
    } else {
      char b[160];
      std::snprintf(b, sizeof(b), "%s：增益类效果还没实装", label);
      BattlePushMsg(b);
      battlePhase_ = BT_ACTION;
      battleTimerMs_ = 700;
      return false;
    }
  } else if (sp->kind == tzh::SK_CURE) {
    ClearStatusByKind(&pStatus_, true);
    char b[160];
    std::snprintf(b, sizeof(b), "%s：解除了所有状态", label);
    BattlePushMsg(b);
  } else {
    char b[160];
    std::snprintf(b, sizeof(b), "%s：这类效果还没实装", label);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }

  battlePhase_ = BT_ACTION;
  battleTimerMs_ = 900;
  return true;
}

// 结算失败时把 CastSpell 预扣的资源退回（保持「失败不耗蓝」的原行为）。
void MapScene::RefundSpellCost(int spellId) {
  const tzh::CompiledSpell* sp = tzh::Spell6ById(spellId);
  if (sp == nullptr) {
    return;
  }
  if (sp->costKind == tzh::SC_SPIRIT) {
    pSp_ = std::min(pMaxSp_, pSp_ + sp->cost);
  } else if (sp->costKind == tzh::SC_MP) {
    pMp_ = std::min(pMaxMp_, pMp_ + sp->cost);
  }
  SDL_Log("battle: SPELLFX spell=%d 结算失败，退回资源 %d（sp=%d mp=%d）", spellId, sp->cost,
          pSp_, pMp_);
}

bool MapScene::PlaySpellFx(int spellId) {
  const tzh::MagicAnim* anim = tzh::MagicAnimBySpell(spellId);
  if (anim == nullptr) {
    SDL_Log("battle: spell %d 没有 all_magic.tsw 动画映射（129/130），立即结算", spellId);
    return false;
  }
  if (!spellFx_.Ready()) {
    return false;
  }
  return spellFx_.Play(static_cast<uint32_t>(anim->seq), anim->frames, pendingSpellX_,
                       pendingSpellY_);
}

void MapScene::OpenItemMenu() {
  if (inv_.empty()) {
    BattlePushMsg("背包是空的");
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return;
  }
  itemSel_ = 0;
  battlePhase_ = BT_ITEM;
}

// 用掉一件（slot 下标）；返回 true 表示真的消耗了
bool MapScene::UseItem(int slot) {
  if (slot < 0 || slot >= static_cast<int>(inv_.size())) {
    return false;
  }
  InvSlot& s = inv_[slot];
  const tzh::CompiledItem* it = tzh::ItemById(s.itemId);
  if (it == nullptr) {
    return false;
  }
  if (s.count <= 0) {
    char b[96];
    std::snprintf(b, sizeof(b), "%s 已经用完了", it->name);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }
  int healed = 0;
  int* cur = nullptr;
  int maxV = 0;
  const char* label = nullptr;
  if (it->healHp > 0) {
    cur = &pHp_;
    maxV = pMaxHp_;
    label = "生命";
    healed = it->healHpPct ? maxV * it->healHp / 100 : it->healHp;
  } else if (it->healMp > 0) {
    cur = &pMp_;
    maxV = pMaxMp_;
    label = "体力";
    healed = it->healMpPct ? maxV * it->healMp / 100 : it->healMp;
  } else {
    // 攻防敏类、解除状态类、剧情物：本轮还没有对应系统
    char b[128];
    std::snprintf(b, sizeof(b), "%s：这个效果还没实装", it->name);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }
  if (*cur >= maxV) {
    char b[128];
    std::snprintf(b, sizeof(b), "%s已满，用不上%s", label, it->name);
    BattlePushMsg(b);
    battlePhase_ = BT_ACTION;
    battleTimerMs_ = 700;
    return false;
  }
  const int before = *cur;
  *cur = std::min(maxV, *cur + healed);
  const int real = *cur - before;
  --s.count;
  char b[160];
  std::snprintf(b, sizeof(b), "使用%s 回复%s %d（剩 %d 个）", it->name, label, real, s.count);
  BattlePushMsg(b);
  battlePhase_ = BT_ACTION;
  battleTimerMs_ = 900;
  return true;
}

// battle.ffd 的 bgId → all_map2.tsw 的 seq（640x400）
SDL_Texture* MapScene::BattleBackground(int bgId) {
  if (mapTsw_.Records().empty() || bgId <= 0) {
    return nullptr;
  }
  const int idx = mapTsw_.IndexBySeq(static_cast<uint32_t>(bgId));
  if (idx < 0) {
    SDL_Log("battle: bg %d 在 all_map2.tsw 里找不到", bgId);
    return nullptr;
  }
  RgbaImage img;
  if (!mapTsw_.DecodeFrame(static_cast<size_t>(idx), 0, &img)) {
    return nullptr;
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  SDL_Log("battle: bg %d -> seq %d %ux%u", bgId, bgId, img.width, img.height);
  return tex;
}

// 按 battle.ffd 的场景开战：真实敌组 + 真实站位 + 真实背景。
// 坐标换算按 agent 实测的「原版 640x480、全局 s=1.5、水平居中 +160」。
void MapScene::BattleStartScene(int sceneId) {
  const tzh::BattleSceneDef* def = nullptr;
  for (int i = 0; i < tzh::kBattleSceneCount; ++i) {
    if (tzh::kBattleScenes[i].sceneId == sceneId) {
      def = &tzh::kBattleScenes[i];
      break;
    }
  }
  if (def == nullptr) {
    BattleStart({}, false);
    return;
  }
  battlePhase_ = BT_INTRO;
  battleTimerMs_ = 800;
  battleTurn_ = 1;
  battleEscaped_ = false;
  battleWon_ = false;
  defending_ = false;
  cmdSel_ = 0;
  targetSel_ = 0;
  enemySel_ = 0;
  enemies_.clear();
  floatNums_.clear();
  battleLog_.clear();
  constexpr float kBattleScale = 1.5f;   // 640x480 -> 960x720
  constexpr float kOffsetX = (1280.0f - 640.0f * kBattleScale) / 2.0f;  // 160
  int spawned = 0;
  bool anyBoss = false;
  for (int i = 0; i < 6; ++i) {
    const int monId = def->enemy[i];
    if (monId <= 0) {
      continue;
    }
    const tzh::CompiledMonStat* m = tzh::MonStatByCode(0x8000 + monId);
    if (m == nullptr) {
      continue;
    }
    BattleEnemy e;
    e.name = m->name;
    e.maxHp = m->hp;
    e.atk = m->atk;
    e.def = m->def;
    e.spd = m->spd;
    e.id = m->code;
    e.hp = e.maxHp;
    e.alive = true;
    e.boss = (m->hp >= 2500);
    anyBoss = anyBoss || e.boss;
    e.hx = kOffsetX + static_cast<float>(def->x[i]) * kBattleScale;
    e.hy = static_cast<float>(def->y[i]) * kBattleScale;
    enemies_.push_back(e);
    ++spawned;
  }
  // 场景里查不到怪就退回随机
  if (spawned == 0) {
    BattleStart({}, false);
    return;
  }
  PreparePlayerForBattle();


  if (battleBgTex_ != nullptr) {
    SDL_DestroyTexture(battleBgTex_);
    battleBgTex_ = nullptr;
  }
  battleBgId_ = def->bgId;
  battleBgTex_ = BattleBackground(def->bgId);

  char head[128];
  std::snprintf(head, sizeof(head), "%s：遭遇 %d 只敌人！", def->name, spawned);
  BattlePushMsg(head);
  RecalibrateEnemyPower(anyBoss);
  SDL_Log("battle: scene %d (%s) bg=%d enemies=%d anyBoss=%d", sceneId, def->name, def->bgId,
          spawned, anyBoss ? 1 : 0);
}

// 等级属性：level.dat 的每级总量（实测：陳靖仇 L1 = 100hp/35mp/力8/耐6/智10/敏24）
void MapScene::ApplyLevelStats() {
  const tzh::LevelStat* st = tzh::findLevelStat(tzh::kCharChenJingchou, playerLevel_);
  if (st == nullptr) {
    return;
  }
  pMaxHp_ = st->hp;
  pMaxMp_ = st->mp;
  pMaxSp_ = st->sp;
  pAtk_ = st->str;        // 力量当基础攻击（真实伤害公式未解，这是占位映射）
  pDef_ = st->endurance;  // 耐力当基础防御
  pSpd_ = st->agi;
}

// 部位判定：武器按 type，防具/饰品的部位按 itemId 段（menu_probe 用攻略交叉验证过）
int MapScene::SlotForItem(const tzh::CompiledItem& it) {
  if (it.type == tzh::IT_WEAPON) {
    return 0;
  }
  if (it.id >= 257 && it.id <= 278) return 1;   // 頭
  if (it.id >= 279 && it.id <= 313) return 2;   // 身
  if (it.id >= 314 && it.id <= 339) return 3;   // 手
  if (it.id >= 340 && it.id <= 364) return 4;   // 足
  if (it.id >= 365 && it.id <= 384) return 5;   // 飾
  if (it.type == tzh::IT_ACCESSORY) return 5;
  return -1;
}

// 7 个槽位的加成累加（不再重置基准，基准由 ApplyLevelStats 给）
void MapScene::ApplyEquipment() {
  constexpr int kHeroMask = 0x80;
  char names[200] = {0};
  for (int i = 0; i < 7; ++i) {
    if (equipIds_[i] < 0) {
      continue;
    }
    const tzh::CompiledItem* it = ItemById(equipIds_[i]);
    if (it == nullptr) {
      continue;
    }
    if (it->who != 0 && (it->who & kHeroMask) == 0) {
      SDL_Log("battle: ⚠ %s 不能给陳靖仇装备（who=0x%02X）", it->name, it->who);
    }
    pAtk_ += it->atk;
    pDef_ += it->def;
    pSpd_ += it->spd;
    for (int k = 0; k < 5; ++k) {
      pElem_[k] += it->elem[k];
    }
    std::strncat(names, it->name, sizeof(names) - std::strlen(names) - 1);
    std::strncat(names, " ", sizeof(names) - std::strlen(names) - 1);
  }
  SDL_Log("battle: equip [%s] -> atk=%d def=%d spd=%d resist 金%d 木%d 水%d 土%d 火%d", names, pAtk_,
          pDef_, pSpd_, pElem_[0], pElem_[1], pElem_[2], pElem_[3], pElem_[4]);
}

// 装备一件（主菜单里按 Enter）：同槽位直接替换，然后重算属性
bool MapScene::EquipItem(int itemId) {
  const tzh::CompiledItem* it = ItemById(itemId);
  if (it == nullptr) {
    return false;
  }
  const int slot = SlotForItem(*it);
  if (slot < 0) {
    return false;
  }
  constexpr int kHeroMask = 0x80;
  if (it->who != 0 && (it->who & kHeroMask) == 0) {
    return false;   // 这件不是陳靖仇能用的
  }
  equipIds_[slot] = itemId;
  ApplyLevelStats();
  for (int k = 0; k < 5; ++k) {
    pElem_[k] = 0;
  }
  ApplyEquipment();
  SDL_Log("menu: 装备 %s -> 槽 %d（atk=%d def=%d spd=%d）", it->name, slot, pAtk_, pDef_, pSpd_);
  return true;
}

int MapScene::PhysicalDamage(int atk, int def, int level) {
  int dmg = atk + 1 + BattleRand(0, level / 3 + 3);
  if (dmg > def) {
    dmg -= def;
  } else {
    dmg = 1;
  }
  return dmg;
}

// 原版没有「按比例缩放攻击」这回事；这一层是本工程为了「没有等级/进度系统」加的护栏。
// 现在伤害公式换成真值（整体减防）后，旧的「atkSum 比例」会算出几乎无伤，
// 所以改成按目标伤害反解缩放：
//   期望单发 = atk*s + 1 + (lv/3+3)/2 - def  ≈ budget/n   →   s = (per + def - 1 - lv/6) / avgAtk
void MapScene::RecalibrateEnemyPower(bool boss) {
  int n = 0;
  long atkSum = 0;
  int lvSum = 0;
  for (const BattleEnemy& e : enemies_) {
    if (!e.alive) {
      continue;
    }
    ++n;
    atkSum += e.atk;
    const tzh::CompiledMonStat* m = tzh::MonStatByCode(e.id);
    lvSum += m ? m->level : playerLevel_;
  }
  if (n == 0 || atkSum == 0) {
    enemyAtkScale_ = 1.0f;
    return;
  }
  const int budget = boss ? pMaxHp_ * 2 / 5 : pMaxHp_ / 3;
  const int per = budget / n;
  const int avgAtk = static_cast<int>(atkSum / n);
  const int avgLv = lvSum / n;
  const int need = per + pDef_ - 1 - avgLv / 6;
  enemyAtkScale_ = std::min(1.2f, std::max(0.10f, static_cast<float>(need) / static_cast<float>(avgAtk)));
  SDL_Log("battle: enemy_atk_scale=%.2f（目标每只 %d 伤害，平均攻 %d 防 %d 级 %d）", enemyAtkScale_,
          per, avgAtk, pDef_, avgLv);
}

// 打之前统一算一次：等级 = 敌人平均等级（clamp 1..60），再叠装备，最后补满 HP/MP
void MapScene::PreparePlayerForBattle() {
  int sumLv = 0;
  int n = 0;
  for (const BattleEnemy& e : enemies_) {
    if (e.maxHp <= 0) {
      continue;
    }
    const tzh::CompiledMonStat* m = tzh::MonStatByCode(e.id);
    if (m != nullptr) {
      sumLv += m->level;
      ++n;
    }
  }
  const int avg = (n > 0) ? (sumLv / n) : 10;
  playerLevel_ = std::min(std::max(avg, 1), 60);
  ApplyLevelStats();
  for (int i = 0; i < 5; ++i) {
    pElem_[i] = 0;
  }
  ApplyEquipment();
  // 原版不会每战补满：HP/MP/TP 来自存档里的队伍记录。
  // 这里只做越界保护，不打满（打满等于白送一次全恢复，与原版不符）。
  if (pHp_ > pMaxHp_) pHp_ = pMaxHp_;
  if (pMp_ > pMaxMp_) pMp_ = pMaxMp_;
  if (pSp_ > pMaxSp_) pSp_ = pMaxSp_;
  if (pHp_ <= 0) pHp_ = 1;   // 兜底：0 血进战斗会立刻失败
  pStatus_.clear();
  // 已习得的仙术：level.dat 里所有 level <= playerLevel_ 且 skillId != 0 的（去重，按 id 升序）
  learnedSpells_.clear();
  for (int lv = 1; lv <= playerLevel_; ++lv) {
    const tzh::LevelStat* ls = tzh::findLevelStat(tzh::kCharChenJingchou, lv);
    if (ls == nullptr || ls->skillId == 0) {
      continue;
    }
    bool dup = false;
    for (int id : learnedSpells_) {
      if (id == ls->skillId) {
        dup = true;
        break;
      }
    }
    if (!dup) {
      learnedSpells_.push_back(ls->skillId);
    }
  }
  SDL_Log("battle: player Lv%d (敌人均级 %d) hp=%d mp=%d sp=%d atk=%d def=%d spd=%d 学会仙术 %zu 个",
          playerLevel_, avg, pMaxHp_, pMaxMp_, pMaxSp_, pAtk_, pDef_, pSpd_,
          learnedSpells_.size());
}

void MapScene::BattleStart(const std::vector<int>& enemyIds, bool boss) {
  battlePhase_ = BT_INTRO;
  battleTimerMs_ = 800;
  battleTurn_ = 1;
  battleEscaped_ = false;
  battleWon_ = false;
  defending_ = false;
  cmdSel_ = 0;
  targetSel_ = 0;
  enemySel_ = 0;
  enemies_.clear();
  floatNums_.clear();
  battleLog_.clear();
  // 先挑对手，再按敌人等级算玩家属性（见 PreparePlayerForBattle）

  // 从真实怪物表里挑对手（MonStats.gen.h，字段已用图鉴逐项验证）
  std::vector<const tzh::CompiledMonStat*> pool;
  for (int i = 0; i < tzh::kCompiledMonStatCount; ++i) {
    const tzh::CompiledMonStat& m = tzh::kCompiledMonStats[i];
    if (m.hp <= 0 || m.level <= 0) {
      continue;
    }
    if (boss) {
      if (m.hp >= 2500 && m.hp <= 9000 && m.level >= 20) {
        pool.push_back(&m);
      }
    } else {
      if (m.level >= 8 && m.level <= 14 && m.hp >= 50 && m.hp <= 400) {
        pool.push_back(&m);
      }
    }
  }
  if (pool.empty()) {  // 兜底：全表
    for (int i = 0; i < tzh::kCompiledMonStatCount; ++i) {
      if (tzh::kCompiledMonStats[i].hp > 0) {
        pool.push_back(&tzh::kCompiledMonStats[i]);
      }
    }
  }

  const int n = boss ? 1 : (enemyIds.empty() ? BattleRand(1, 3) : static_cast<int>(enemyIds.size()));
  for (int i = 0; i < n; ++i) {
    if (pool.empty()) {
      break;
    }
    const tzh::CompiledMonStat* m = pool[static_cast<size_t>(std::rand()) % pool.size()];
    BattleEnemy e;
    e.name = m->name;
    e.maxHp = m->hp;
    e.atk = m->atk;
    e.def = m->def;
    e.spd = m->spd;
    e.boss = boss;
    e.id = m->code;
    e.hp = e.maxHp;
    e.alive = true;
    const float spread = 210.0f;
    e.hx = 640.0f + (static_cast<float>(i) - (static_cast<float>(n) - 1.0f) * 0.5f) * spread;
    e.hy = 330.0f;
    enemies_.push_back(e);
  }
  // 难度护栏：mon.dat 的 atk 是原版中期数值，玩家属性表还没解出（p* 目前是占位）。
  // 原样用会一回合吃 400~500 伤害直接秒杀（QA W52 缺陷 B：3 敌 481 > 420 HP）。
  // 这里按「一回合总伤害 ≤ 玩家最大 HP 的 1/3（BOSS 2/5）」反推一个 ≤1 的系数：
  // 组内相对强弱不变，只做整体缩放。等真实角色属性表接上后删掉这段。
  PreparePlayerForBattle();   // 先算玩家属性（pDef_ 参与缩放反解）
  RecalibrateEnemyPower(boss);

  char head[96];
  if (boss) {
    std::snprintf(head, sizeof(head), "强敌 %s 出现！", enemies_.empty() ? "???" : enemies_[0].name.c_str());
  } else {
    std::snprintf(head, sizeof(head), "遭遇 %d 只敌人！", static_cast<int>(enemies_.size()));
  }
  BattlePushMsg(head);
  SDL_Log("battle: start enemies=%d boss=%d (real stats)", static_cast<int>(enemies_.size()),
          boss ? 1 : 0);
}

void MapScene::BattleEnd() {
  const bool lost = battleLost_;
  battleLost_ = false;
  battlePhase_ = BT_NONE;
  spellFx_.Stop();
  pendingSpell_ = -1;
  pendingSpellTarget_ = 0;
  // D15：刚打完的 3 格内不遇敌，避免「结算完站在原地又立刻踩雷」。
  encounterCooldown_ = kEncounterMinSteps;
  if (lost) {
    // 原版行为：战斗失败 -> 回标题画面，不自动读档、不补血（当前进度就丢在这里）
    titleActive_ = true;
    titleSel_ = 0;
    titleHover_ = -1;
    if (storyPaused_) {
      SDL_Log("battle: 全灭时 script=%d 正在等这场战斗，脚本随进度一起丢弃（原版回标题）",
              storyScript_);
    }
    storyPaused_ = false;
    storyScript_ = 0;
    SDL_Log("battle: 全灭 -> 回标题（原版行为，不读档不补血）hp=%d/%d", pHp_, pMaxHp_);
  }
  // 先清场再续脚本：续脚本可能立刻开下一场战斗（连续 Boss 战），
  // 如果顺序反过来，这里的 clear() 会把新战斗的敌人清掉、destroy 会把新背景销毁。
  if (battleBgTex_ != nullptr) {
    SDL_DestroyTexture(battleBgTex_);
    battleBgTex_ = nullptr;
  }
  battleBgId_ = 0;
  enemies_.clear();
  battleLog_.clear();
  battleMsg_.clear();
  if (!lost) {
    ResumeStoryAfterBattle();
  }
}

void MapScene::BattleCommand(int sel) {
  cmdSel_ = sel;
  switch (sel) {
    case 0: {  // 攻击：进入选目标
      int first = -1;
      for (size_t i = 0; i < enemies_.size(); ++i) {
        if (enemies_[i].alive) {
          first = static_cast<int>(i);
          break;
        }
      }
      if (first < 0) {
        return;
      }
      targetSel_ = first;
      battlePhase_ = BT_TARGET;
      break;
    }
    case 1: {  // 奇术：打开已习得的仙术列表
      OpenSpellMenu();
      break;
    }
    case 2:  // 物品：打开背包列表（真实物品表，见 ItemCatalog.gen.h）
      OpenItemMenu();
      break;
    case 3:  // 防御：本回合敌人伤害减半
      defending_ = true;
      BattlePushMsg("摆出防御姿态（本回合伤害减半）");
      battlePhase_ = BT_ACTION;
      battleTimerMs_ = 700;
      break;
    case 5:  // 法宝：打开法宝列表
      OpenTreasureMenu();
      break;
    case 4:  // 逃跑
      if (BattleRand(1, 100) <= 50) {
        battleEscaped_ = true;
        BattlePushMsg("成功逃离战斗");
        battlePhase_ = BT_ACTION;
        battleTimerMs_ = 900;
      } else {
        BattlePushMsg("逃跑失败！");
        battlePhase_ = BT_ACTION;
        battleTimerMs_ = 700;
      }
      break;
    default:
      break;
  }
}

void MapScene::BattleEnemyTurn() {
  bool anyAlive = false;
  for (const BattleEnemy& e : enemies_) {
    if (e.alive) {
      anyAlive = true;
      break;
    }
  }
  if (!anyAlive) {
    battleWon_ = true;
    battlePhase_ = BT_RESULT;
    battleTimerMs_ = 1600;
    BattlePushMsg("战斗胜利！");
    return;
  }
  // 每个存活敌人依次行动（晚点再加 AI 差异）
  for (BattleEnemy& e : enemies_) {
    if (!e.alive) {
      continue;
    }
    // 先结算它自己身上的状态：中毒掉血，昏睡/定身/石化跳过行动
    const int dot = TickStatus(&e.status);
    if (dot > 0) {
      const int d = std::max(1, e.maxHp * 5 / 100);
      e.hp -= d;
      BattleAddFloat(e.hx, e.hy - 130.0f, d, false, true);
      char db[128];
      std::snprintf(db, sizeof(db), "%s 中毒，损失 %d 生命", e.name.c_str(), d);
      BattlePushMsg(db);
      if (e.hp <= 0) {
        e.hp = 0;
        e.alive = false;
        BattlePushMsg(e.name + " 被击败");
        continue;
      }
    }
    if (HasStatus(e.status, tzh::ST_SLEEP) || HasStatus(e.status, tzh::ST_BIND) ||
        HasStatus(e.status, tzh::ST_PETRIFY)) {
      char sb[128];
      std::snprintf(sb, sizeof(sb), "%s 无法行动", e.name.c_str());
      BattlePushMsg(sb);
      continue;
    }
    int atk = static_cast<int>(std::lround(static_cast<float>(e.atk) * enemyAtkScale_));
    if (atk < 1) {
      atk = 1;
    }
    const tzh::CompiledMonStat* em = tzh::MonStatByCode(e.id);
    int dmg = PhysicalDamage(atk, pDef_, em ? em->level : playerLevel_);
    const bool crit = BattleRand(1, 100) <= 8;
    if (crit) {
      dmg = dmg * 3 / 2;
    }
    if (defending_) {  // 原版防御指令 = ×2/3（0x96d48 实测：dmg - dmg/3），不是减半
      const int raw = dmg;
      dmg = std::max(1, dmg - dmg / 3);
      SDL_Log("battle: defend reduce %d -> %d", raw, dmg);
    }
    if (invincibleTurns_ > 0) {   // 玉佛印·無敵
      --invincibleTurns_;
      char b[128];
      std::snprintf(b, sizeof(b), "%s 的攻击被無敵挡下（还剩 %d 回合）", e.name.c_str(),
                    invincibleTurns_);
      BattlePushMsg(b);
      continue;
    }
    pHp_ -= dmg;
    BattleAddFloat(175.0f, 430.0f, dmg, crit, false);
    if (counterPct_ > 0) {        // 歸靈指套·逆攻：把一部分伤害反弹
      const int back = std::max(1, dmg * counterPct_ / 100);
      e.hp -= back;
      char cb[128];
      std::snprintf(cb, sizeof(cb), "逆攻反弹 %d 伤害给 %s", back, e.name.c_str());
      BattlePushMsg(cb);
      if (e.hp <= 0) {
        e.hp = 0;
        e.alive = false;
        BattlePushMsg(e.name + " 被击败");
      }
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s %s%s 造成 %d 伤害", e.name.c_str(),
                  crit ? "会心一击" : "攻击", defending_ ? "（被挡下大半）" : "", dmg);
    BattlePushMsg(buf);
    if (pHp_ <= 0) {
      pHp_ = 0;
      battleLost_ = true;
      battlePhase_ = BT_RESULT;
      battleTimerMs_ = 1800;
      BattlePushMsg("你被打倒了……");
      return;
    }
  }
  defending_ = false;  // 防御只保本回合
  // 玩家身上的状态也走一回合
  const int pdot = TickStatus(&pStatus_);
  if (pdot > 0) {
    const int d = std::max(1, pMaxHp_ * 5 / 100);
    pHp_ -= d;
    char db[128];
    std::snprintf(db, sizeof(db), "中毒，损失 %d 生命", d);
    BattlePushMsg(db);
    if (pHp_ <= 0) {
      pHp_ = 0;
      battleLost_ = true;
      battlePhase_ = BT_RESULT;
      battleTimerMs_ = 1800;
      BattlePushMsg("你被打倒了……");
      return;
    }
  }
  ++battleTurn_;
  battlePhase_ = BT_COMMAND;
  cmdSel_ = 0;
}

void MapScene::BattleHandleKey(SDL_Keycode key) {
  if (battlePhase_ == BT_TREASURE) {
    const int n = tzh::kCompiledTreasureCount;
    if (key == SDLK_UP || key == SDLK_W) {
      treasureSel_ = (treasureSel_ + n - 1) % n;
      return;
    }
    if (key == SDLK_DOWN || key == SDLK_S) {
      treasureSel_ = (treasureSel_ + 1) % n;
      return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
      UseTreasure(treasureSel_);
      return;
    }
    if (key == SDLK_ESCAPE) {
      battlePhase_ = BT_COMMAND;
      return;
    }
    return;
  }
  if (battlePhase_ == BT_SPELL) {
    const int n = static_cast<int>(learnedSpells_.size());
    if (key == SDLK_UP || key == SDLK_W) {
      spellSel_ = (spellSel_ + n - 1) % n;
      return;
    }
    if (key == SDLK_DOWN || key == SDLK_S) {
      spellSel_ = (spellSel_ + 1) % n;
      return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
      CastSpell(learnedSpells_[static_cast<size_t>(spellSel_)]);
      return;
    }
    if (key == SDLK_ESCAPE) {
      battlePhase_ = BT_COMMAND;
      return;
    }
    return;
  }
  if (battlePhase_ == BT_ITEM) {
    const int n = static_cast<int>(inv_.size());
    if (key == SDLK_UP || key == SDLK_W) {
      itemSel_ = (itemSel_ + n - 1) % n;
      return;
    }
    if (key == SDLK_DOWN || key == SDLK_S) {
      itemSel_ = (itemSel_ + 1) % n;
      return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
      UseItem(itemSel_);
      return;
    }
    if (key == SDLK_ESCAPE) {
      battlePhase_ = BT_COMMAND;   // 取消，回命令
      return;
    }
    return;
  }
  if (battlePhase_ == BT_COMMAND) {
    if (key == SDLK_UP || key == SDLK_W) {
      cmdSel_ = (cmdSel_ + 5) % 6;
      return;
    }
    if (key == SDLK_DOWN || key == SDLK_S) {
      cmdSel_ = (cmdSel_ + 1) % 6;
      return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
      BattleCommand(cmdSel_);
      return;
    }
    return;
  }
  if (battlePhase_ == BT_TARGET) {
    // 左右切换存活目标
    int dir = 0;
    if (key == SDLK_LEFT || key == SDLK_A) {
      dir = -1;
    } else if (key == SDLK_RIGHT || key == SDLK_D) {
      dir = 1;
    }
    if (dir != 0) {
      int idx = targetSel_;
      for (int k = 0; k < static_cast<int>(enemies_.size()); ++k) {
        idx = (idx + dir + static_cast<int>(enemies_.size())) % static_cast<int>(enemies_.size());
        if (enemies_[idx].alive) {
          targetSel_ = idx;
          break;
        }
      }
      return;
    }
    if (key == SDLK_ESCAPE) {
      battlePhase_ = BT_COMMAND;
      return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
      if (targetSel_ >= 0 && targetSel_ < static_cast<int>(enemies_.size()) &&
          enemies_[targetSel_].alive) {
        BattleEnemy& e = enemies_[targetSel_];
        int dmg = PhysicalDamage(pAtk_, e.def, playerLevel_);
        const bool crit = BattleRand(1, 100) <= 10;   // 会心没解出来，倍率沿用占位 1.5
        if (crit) {
          dmg = dmg * 3 / 2;
        }
        if (chargeMul_ > 1) {   // 奇魄古玉·蓄勁
          dmg *= chargeMul_;
          chargeMul_ = 1;
        }
        if (aoeNext_ > 0) {     // 武神魂玉·群攻：这一下打全体
          aoeNext_ = 0;
          for (BattleEnemy& tgt : enemies_) {
            if (tgt.alive) {
              ApplyPlayerHit(tgt, dmg, crit);
            }
          }
        } else if (comboNext_ > 0) {   // 電光聖鐲/姜公膽·連擊：两段
          comboNext_ = 0;
          ApplyPlayerHit(e, dmg, crit);
          if (e.alive) {
            ApplyPlayerHit(e, dmg, crit);
          }
        } else {
          ApplyPlayerHit(e, dmg, crit);
        }
        battlePhase_ = BT_ACTION;
        battleTimerMs_ = 800;
      }
      return;
    }
    return;
  }
  if (battlePhase_ == BT_OVER) {
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE ||
        key == SDLK_ESCAPE) {
      BattleEnd();
    }
    return;
  }
}

// 物品图标：all_item.tsw 里每张 120x220 图鉴卡（条目名就是物品码，如 "3142"）

// 图鉴头像：all_char.tsw 的 59 号槽（120x220 立绘）。recId 就是 BattleSprites 的 actor。
SDL_Texture* MapScene::SysFrame(int seq, int frame) {
  if (sysTsw_.Records().empty()) {
    return nullptr;
  }
  const auto key = std::make_pair(seq, frame);
  auto it = sysFrameTex_.find(key);
  if (it != sysFrameTex_.end()) {
    return it->second;
  }
  RgbaImage img;
  if (seq < 0 || static_cast<size_t>(seq) >= sysTsw_.Records().size() ||
      !sysTsw_.DecodeFrame(static_cast<size_t>(seq), frame, &img)) {
    sysFrameTex_[key] = nullptr;
    return nullptr;
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  sysFrameTex_[key] = tex;
  return tex;
}

// 原版九宫皮肤：帧序 左上/上/右上/左/中/右/左下/下/右下（uifidelity_probe/ninepatch.md）
void MapScene::DrawNinePatch(SDL_Renderer* renderer, int seq, const SDL_FRect& dst, float corner,
                             float scale) {
  SDL_Texture* f[9];
  for (int i = 0; i < 9; ++i) {
    f[i] = SysFrame(seq, i);
    if (f[i] == nullptr) {
      return;   // 缺帧就整体不画，别画半张皮
    }
  }
  const float c = corner * scale;
  const float x0 = dst.x;
  const float y0 = dst.y;
  const float x1 = dst.x + c;
  const float x2 = dst.x + dst.w - c;
  const float y1 = dst.y + c;
  const float y2 = dst.y + dst.h - c;
  // 四角（固定尺寸）
  SDL_FRect tl{x0, y0, c, c}, tr{x2, y0, c, c}, bl{x0, y2, c, c}, br{x2, y2, c, c};
  SDL_RenderTexture(renderer, f[0], nullptr, &tl);
  SDL_RenderTexture(renderer, f[2], nullptr, &tr);
  SDL_RenderTexture(renderer, f[6], nullptr, &bl);
  SDL_RenderTexture(renderer, f[8], nullptr, &br);
  // 边（单向拉伸）
  SDL_FRect top{x1, y0, x2 - x1, c}, bottom{x1, y2, x2 - x1, c};
  SDL_FRect left{x0, y1, c, y2 - y1}, right{x2, y1, c, y2 - y1};
  SDL_RenderTexture(renderer, f[1], nullptr, &top);
  SDL_RenderTexture(renderer, f[7], nullptr, &bottom);
  SDL_RenderTexture(renderer, f[3], nullptr, &left);
  SDL_RenderTexture(renderer, f[5], nullptr, &right);
  // 中（双向拉伸）
  SDL_FRect mid{x1, y1, x2 - x1, y2 - y1};
  SDL_RenderTexture(renderer, f[4], nullptr, &mid);
}

SDL_Texture* MapScene::MonIcon(int recId) {
  if (charTsw_.Records().empty() || recId <= 0) {
    return nullptr;
  }
  auto cached = monIconTex_.find(recId);
  if (cached != monIconTex_.end()) {
    return cached->second;
  }
  // 立绘查表（MonPortrait.gen.h）：表是逐条解析 all_char.tsw 条目名得到的，
  // recId → "<actor>--59" → TSW 记录号，有据可查。
  // 查不到就返回 -1，宁可不画也不拿错图糊上去：
  //   · 旧 BattleSprites.gen.h 的 seq_portrait 字段错位，一只像被 18 只怪共用；
  //   · 自己拼 "<recId>--59" 也不可靠（角色补零到 3 位、怪物不补零）。
  const int seq = tzh::MonPortraitSeq(recId);
  if (seq < 0 || static_cast<size_t>(seq) >= charTsw_.Records().size()) {
    monIconTex_[recId] = nullptr;
    return nullptr;
  }
  RgbaImage img;
  if (!charTsw_.DecodeFrame(static_cast<size_t>(seq), 0, &img)) {
    monIconTex_[recId] = nullptr;
    return nullptr;
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  if (monIconTex_.size() > 80) {
    for (auto& kv : monIconTex_) {
      if (kv.second != nullptr) {
        SDL_DestroyTexture(kv.second);
      }
    }
    monIconTex_.clear();
  }
  monIconTex_[recId] = tex;
  return tex;
}

SDL_Texture* MapScene::ItemIcon(int itemCode) {
  if (itemTsw_.Records().empty() || itemCode <= 0) {
    return nullptr;
  }
  auto cached = itemIconTex_.find(itemCode);
  if (cached != itemIconTex_.end()) {
    return cached->second;
  }
  char key[16];
  std::snprintf(key, sizeof(key), "%d", itemCode);
  auto it = itemRecByName_.find(key);
  if (it == itemRecByName_.end()) {
    itemIconTex_[itemCode] = nullptr;   // 记住「没有」，别反复找
    return nullptr;
  }
  RgbaImage img;
  if (!itemTsw_.DecodeFrame(static_cast<size_t>(it->second), 0, &img)) {
    itemIconTex_[itemCode] = nullptr;
    return nullptr;
  }
  SDL_Texture* tex = CreateTextureFromImage(renderer_, img);
  // 缓存上限：超过 60 张就整体清掉（列表一屏 11 行，翻页也不会爆显存）
  if (itemIconTex_.size() > 60) {
    for (auto& kv : itemIconTex_) {
      if (kv.second != nullptr) {
        SDL_DestroyTexture(kv.second);
      }
    }
    itemIconTex_.clear();
  }
  itemIconTex_[itemCode] = tex;
  return tex;
}

int MapScene::MenuRowCount() const {
  switch (menuTab_) {
    case 0:   // 物品：图鉴视图（全表，持有的显示数量）
      return tzh::kCompiledItemCount;
    case 1:   // 裝備：武器/頭/身/手/足/飾/法寶 七格
      return 7;
    case 2:   // 奇術：全表（只算能显示的行，避免尾部空行）
      return static_cast<int>(spellRows_.size());
    case 3:   // 煉妖：攻略《煉化表》373 条（Alchemy.gen.h）
      return tzh::kAlchemyRecipeCount;
    case 4:   // 符鬼：5 只符鬼（读 swdghost.dat）+ 79 条奇術表
      return tzh::kGhostRecordCount + tzh::kGhostSpellCount;
    case 5:   // 天書：系统页（存檔/讀取/記載/設定/離開）；記載 → 神魔異事錄 159 条
      return menuBook_ ? tzh::kBestiaryRowCount : 5;
    case 6:   // 圖鑑：直连神魔異事錄（原版是从天書→記載进，这里给一个显式入口）
      return tzh::kBestiaryRowCount;
    default:
      return 0;
  }
}

bool MapScene::MenuRowAt(int i, std::string* col1, std::string* col2, std::string* col3) const {
  char buf[160];
  if (menuTab_ == 0) {
    if (i < 0 || i >= tzh::kCompiledItemCount) {
      return false;
    }
    const tzh::CompiledItem& item = tzh::kCompiledItems[i];
    *col1 = item.name;
    int held = 0;
    for (const InvSlot& sl : inv_) {
      if (sl.itemId == item.id) {
        held = sl.count;
      }
    }
    if (held > 0) {
      std::snprintf(buf, sizeof(buf), "x%d", held);
    } else {
      std::snprintf(buf, sizeof(buf), "-");
    }
    *col2 = buf;
    *col3 = item.effect;
    return true;
  }
  if (menuTab_ == 1) {
    static const char* kSlots[7] = {"武器", "頭", "身", "手", "足", "飾", "法寶"};
    // 部位按 id 段判定（itemId 1..384）：頭 257-278 / 身 279-313 / 手 314-339 / 足 340-364 / 飾 365-384
    static const int kLo[7] = {0, 257, 279, 314, 340, 365, 0};
    static const int kHi[7] = {0, 278, 313, 339, 364, 384, 0};
    if (i < 0 || i >= 7) {
      return false;
    }
    (void)kLo;
    (void)kHi;
    const int eid = equipIds_[i];
    const tzh::CompiledItem* it = (eid >= 0) ? ItemById(eid) : nullptr;
    *col1 = std::string(kSlots[i]) + " " + (it ? it->name : "（空）");
    if (it != nullptr) {
      std::snprintf(buf, sizeof(buf), "攻%+d 防%+d 敏%+d", it->atk, it->def, it->spd);
      *col2 = buf;
      *col3 = it->effect;
    } else {
      *col2 = "";
      *col3 = (i == 6) ? "法宝：战斗中用「法宝」指令" : "这一格还没有装备";
    }
    return true;
  }
  if (menuTab_ == 2) {
    if (i < 0 || i >= static_cast<int>(spellRows_.size())) {
      return false;
    }
    const tzh::CompiledSpell* sp = tzh::Spell6ById(spellRows_[static_cast<size_t>(i)]);
    if (sp == nullptr) {
      return false;
    }
    *col1 = sp->name[0] != 0 ? sp->name : sp->text;
    if (sp->cost > 0) {
      // 只写数字：带了「靈力/體力/氣」两个字会把第二列撑宽、压到右边详情栏上
      std::snprintf(buf, sizeof(buf), "%d", sp->cost);
      *col2 = buf;
    } else {
      *col2 = "";
    }
    *col3 = sp->text;
    return true;
  }
  if (menuTab_ == 3) {   // 煉妖：攻略《煉化表》全表
    if (i < 0 || i >= tzh::kAlchemyRecipeCount) {
      return false;
    }
    const tzh::AlchemyRecipe& r = tzh::kAlchemyRecipes[i];
    *col1 = r.outName;
    // col2 只放成品等级：完整配方放右详情，否则长配方会压到详情栏上
    std::snprintf(buf, sizeof(buf), "Lv%d", r.outLevel);
    *col2 = buf;

    // 详情：成品等级 / 分段 / 原料全称（带等级）/ 公式复核
    std::string d = std::string(zhHans_ ? "成品等级：" : "成品等級：");
    std::snprintf(buf, sizeof(buf), "%d", r.outLevel);
    d += buf;
    d += zhHans_ ? "　分类：" : "　分類：";
    d += r.section;
    d += zhHans_ ? "　原料：" : "　原料：";
    d += r.in1Name;
    std::snprintf(buf, sizeof(buf), "(Lv%d) + ", r.in1Level);
    d += buf;
    d += r.in2Name;
    std::snprintf(buf, sizeof(buf), "(Lv%d)", r.in2Level);
    d += buf;
    // 反汇编出来的等级公式：(lv1+lv2)/2+3，和攻略表逐条对照过（物品段 90.1% 命中）
    std::snprintf(buf, sizeof(buf), zhHans_ ? "　公式算得 Lv%d" : "　公式算得 Lv%d",
                  tzh::AlchemyOutLevel(r.in1Level, r.in2Level));
    d += buf;
    *col3 = d;
    return true;
  }
  if (menuTab_ == 4) {   // 符鬼
    if (i < 0) {
      return false;
    }
    if (i < tzh::kGhostRecordCount) {
      // 前 5 行：五系符鬼，数值直接来自原版 swdghost.dat
      const GhostLiveState& g = gGhostLive[i];
      *col1 = tzh::kGhostNames[i];
      if (!g.valid) {
        *col2 = zhHans_ ? "无数据" : "無資料";
        *col3 = zhHans_ ? "swdghost.dat 未载入" : "swdghost.dat 未載入";
        return true;
      }
      std::snprintf(buf, sizeof(buf), zhHans_ ? "悟性%d 饱食%d" : "悟性%d 飽食%d",
                    g.comprehension, g.satiety);
      *col2 = buf;
      std::string d = zhHans_ ? "力量：" : "力量：";
      std::snprintf(buf, sizeof(buf), "%d　%s：%d　%s：%d　%s：%d　%s：%d", g.power,
                    zhHans_ ? "灵力" : "靈力", g.spirit, zhHans_ ? "精魄" : "精魄", g.soul,
                    zhHans_ ? "智慧" : "智慧", g.wisdom, zhHans_ ? "敏捷" : "敏捷", g.agility);
      d += buf;
      std::snprintf(buf, sizeof(buf), zhHans_ ? "　状态：%d　伪时：%d" : "　狀態：%d　偽時：%d",
                    g.state, g.pseudoHour);
      d += buf;
      std::snprintf(buf, sizeof(buf), zhHans_ ? "　奇术槽：[%d %d %d %d]" : "　奇術槽：[%d %d %d %d]",
                    g.magic[0], g.magic[1], g.magic[2], g.magic[3]);
      d += buf;
      // 本系可学 / 不可学
      int can = 0;
      int forbidden = 0;
      for (int k = 0; k < tzh::kGhostSpellCount; ++k) {
        if (tzh::GhostCanLearn(i, tzh::kGhostSpells[k].elem)) {
          ++can;
        } else {
          ++forbidden;
        }
      }
      std::snprintf(buf, sizeof(buf), zhHans_ ? "　可学奇术 %d 条（禁 %d）" : "　可學奇術 %d 條（禁 %d）",
                    can, forbidden);
      d += buf;
      *col3 = d;
      return true;
    }
    // 后面：符鬼奇術表，喂哪只怪学哪招
    const int si = i - tzh::kGhostRecordCount;
    if (si >= tzh::kGhostSpellCount) {
      return false;
    }
    const tzh::GhostSpell& sp = tzh::kGhostSpells[si];
    *col1 = sp.spell;
    std::snprintf(buf, sizeof(buf), "%s系 %s", tzh::kGhostElemNames[sp.elem],
                  sp.powerLabel[0] != 0 ? sp.powerLabel : "");
    *col2 = buf;
    std::string d = zhHans_ ? "喂 " : "餵 ";
    d += sp.monster;
    std::snprintf(buf, sizeof(buf), "(Lv%d)　%s %d　%s", sp.monsterLevel,
                  zhHans_ ? "威力" : "威力", sp.power,
                  sp.single ? (zhHans_ ? "单体" : "單體") : (zhHans_ ? "全体" : "全體"));
    d += buf;
    if (sp.spellId > 0) {
      std::snprintf(buf, sizeof(buf), "　id=0x%04X", sp.spellId);
      d += buf;
    }
    if (sp.restriction[0] != 0) {
      d += "　";
      d += sp.restriction;
    }
    *col3 = d;
    return true;
  }
  if (menuTab_ == 5 && !menuBook_) {   // 天書 = 系统页
    if (i < 0 || i >= 5) {
      return false;
    }
    static const char* const kSysTrad[5] = {"存檔", "讀取", "記載", "設定", "離開"};
    static const char* const kSysHans[5] = {"存档", "读取", "记载", "设定", "离开"};
    static const char* const kSysDescTrad[5] = {
        "把当前进度写进存档（save.txt）",
        "读取已有存档（原版 5 个槽位）",
        "打开神魔異事錄：159 只怪物的圖鑑 / 辨識率",
        "設定：繁简切换等选项",
        "離開：关闭菜单，回到地图"};
    static const char* const kSysDescHans[5] = {
        "把当前进度写进存档（save.txt）",
        "读取已有存档（原版 5 个槽位）",
        "打开神魔异事录：159 只怪物的图鉴 / 辨识率",
        "设定：繁简切换等选项",
        "离开：关闭菜单，回到地图"};
    *col1 = (zhHans_ ? kSysHans : kSysTrad)[i];
    *col2 = "";
    *col3 = (zhHans_ ? kSysDescHans : kSysDescTrad)[i];
    return true;
  }
  if ((menuTab_ == 5 && menuBook_) || menuTab_ == 6) {   // 記載 / 圖鑑 → 神魔異事錄
    if (i < 0 || i >= tzh::kBestiaryRowCount) {
      return false;
    }
    const tzh::BestiaryRow& row = tzh::kBestiaryRows[i];
    static const char* const kTypeZh[2][12] = {
        {"天神", "魔神", "神獸", "魔獸", "仙靈", "妖靈",
         "精怪", "活屍", "鬼魂", "人族", "生物", "特殊"},
        {"天神", "魔神", "神兽", "魔兽", "仙灵", "妖灵",
         "精怪", "活尸", "鬼魂", "人族", "生物", "特殊"},
    };
    const int ti = (row.type >= 0 && row.type < 12) ? row.type : 11;
    const char* typeName = kTypeZh[zhHans_ ? 1 : 0][ti];
    *col1 = row.name;
    std::snprintf(buf, sizeof(buf), "%s Lv%d", typeName, row.level);
    *col2 = buf;

    // 详情：类型 / 等级 / HP / 辨識率 / 收伏地点
    // 辨識率目前恒为「未收錄」—— Fame.dat 不在安装数据里（原版首个存档才生成），
    // 规则是打败或炼化各 +5%（20 次 = 100%），以后接进存档再显示真实百分比。
    // 显式分行：右栏被立绘占掉 ~160px，靠字数硬切会把「60」「1300」切成两行
    std::string d = std::string(zhHans_ ? "类型：" : "類型：") + typeName;
    std::snprintf(buf, sizeof(buf), zhHans_ ? "\n等级：%d\nHP：%d" : "\n等級：%d\nHP：%d",
                  row.level, row.hp);
    d += buf;
    d += zhHans_ ? "\n辨识率：未收录" : "\n辨識率：未收錄";
    d += zhHans_ ? "\n收伏地点：" : "\n收伏地點：";
    if (row.locations != nullptr && row.locations[0] != '\0') {
      d += row.locations;
    } else {
      d += "—";
    }
    *col3 = d;
    return true;
  }
  return false;
}

// 法宝列表：27 件全列（未实装的会明说），带体力/灵力消耗
void MapScene::DrawTreasureMenu(SDL_Renderer* renderer, const FontAtlas& font) {
  if (battlePhase_ != BT_TREASURE) {
    return;
  }
  const int n = tzh::kCompiledTreasureCount;
  const int kVisible = 18;                     // 27 件放不下，滚动窗口
  const int first = std::max(0, std::min(treasureSel_ - kVisible / 2, n - kVisible));
  const float boxH = 56.0f + static_cast<float>(kVisible) * 26.0f + 44.0f;
  SDL_FRect box{700.0f, 120.0f, 560.0f, boxH};
  SDL_SetRenderDrawColor(renderer, 18, 16, 24, 242);
  SDL_RenderFillRect(renderer, &box);
  SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
  SDL_RenderRect(renderer, &box);
  DrawChinese(renderer, static_cast<int>(box.x) + 16, static_cast<int>(box.y) + 8, 1.05f, "法宝",
              0, nullptr);
  for (int k = 0; k < kVisible && first + k < n; ++k) {
    const int i = first + k;
    const tzh::CompiledTreasure& t = tzh::kCompiledTreasures[i];
    const bool sel = (i == treasureSel_);
    const int rowY = static_cast<int>(box.y) + 38 + k * 26;
    if (sel) {
      SDL_FRect row{box.x + 6.0f, static_cast<float>(rowY) - 3.0f, box.w - 12.0f, 24.0f};
      SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
      SDL_RenderFillRect(renderer, &row);
    }
    DrawChinese(renderer, static_cast<int>(box.x) + 18, rowY, 0.85f, t.name, 0, nullptr);
    const char* tag = (t.effect == tzh::TE_NONE) ? "未实装" : (t.cmd[0] ? t.cmd : "可用");
    DrawChinese(renderer, static_cast<int>(box.x) + 190, rowY, 0.8f, tag, 0, nullptr);
    if (t.cost > 0) {
      char c[24];
      std::snprintf(c, sizeof(c), "%d", t.cost);
      font.DrawText(renderer, static_cast<int>(box.x) + 330, rowY + 4, 1, c);
    }
  }
  DrawMixedText(renderer, font, static_cast<int>(box.x) + 16,
                static_cast<int>(box.y + 38.0f + static_cast<float>(kVisible) * 26.0f + 10.0f), 0.85f,
                "上下选择  Enter 使用  Esc 返回");
}

// 奇术列表：名字（没名字就显示效果原文）+ 消耗；当前资源不够的标灰
void MapScene::DrawSpellMenu(SDL_Renderer* renderer, const FontAtlas& font) {
  if (battlePhase_ != BT_SPELL || learnedSpells_.empty()) {
    return;
  }
  const int n = static_cast<int>(learnedSpells_.size());
  const int kVisible = 11;                     // Lv60 有 26 个，滚动窗口
  const int first = std::max(0, std::min(spellSel_ - kVisible / 2, n - kVisible));
  const float boxH = 56.0f + static_cast<float>(kVisible) * 34.0f + 46.0f;
  SDL_FRect box{660.0f, 150.0f, 560.0f, boxH};
  SDL_SetRenderDrawColor(renderer, 18, 16, 24, 242);
  SDL_RenderFillRect(renderer, &box);
  SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
  SDL_RenderRect(renderer, &box);
  DrawChinese(renderer, static_cast<int>(box.x) + 16, static_cast<int>(box.y) + 10, 1.1f, "奇术",
              0, nullptr);
  for (int k = 0; k < kVisible && first + k < n; ++k) {
    const int i = first + k;
    const tzh::CompiledSpell* sp = tzh::Spell6ById(learnedSpells_[static_cast<size_t>(i)]);
    if (sp == nullptr) {
      continue;
    }
    const bool sel = (i == spellSel_);
    const int rowY = static_cast<int>(box.y) + 44 + k * 34;
    if (sel) {
      SDL_FRect row{box.x + 8.0f, static_cast<float>(rowY) - 4.0f, box.w - 16.0f, 30.0f};
      SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
      SDL_RenderFillRect(renderer, &row);
    }
    const char* label = sp->name[0] != 0 ? sp->name : sp->text;
    DrawChinese(renderer, static_cast<int>(box.x) + 24, rowY, 0.95f, label, 0, nullptr);
    if (sp->cost > 0) {
      char c[32];
      std::snprintf(c, sizeof(c), "%d", sp->cost);
      font.DrawText(renderer, static_cast<int>(box.x) + 300, rowY + 4, 1, c);
    }
  }
  DrawMixedText(renderer, font, static_cast<int>(box.x) + 16,
                static_cast<int>(box.y + 44.0f + static_cast<float>(kVisible) * 34.0f + 14.0f), 0.85f,
                "上下选择  Enter 施放  Esc 返回");
}

// 战斗中「物品」列表：名称 + 数量 + 效果原文（数据全部来自 ItemCatalog.gen.h）
void MapScene::DrawItemMenu(SDL_Renderer* renderer, const FontAtlas& font) {
  if (battlePhase_ != BT_ITEM) {
    return;
  }
  // 面板高度随物品数变化（区块5 的初始背包有 5 种，固定 250 会让最后一行压到页脚）
  const int n = static_cast<int>(inv_.size());
  const float boxH = 56.0f + static_cast<float>(n) * 40.0f + 46.0f;
  SDL_FRect box{660.0f, 380.0f, 560.0f, boxH};
  SDL_SetRenderDrawColor(renderer, 18, 16, 24, 242);
  SDL_RenderFillRect(renderer, &box);
  SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
  SDL_RenderRect(renderer, &box);
  DrawChinese(renderer, static_cast<int>(box.x) + 16, static_cast<int>(box.y) + 10, 1.1f, "物品",
              0, nullptr);
  for (size_t i = 0; i < inv_.size(); ++i) {
    const InvSlot& s = inv_[i];
    const tzh::CompiledItem* it = tzh::ItemById(s.itemId);
    if (it == nullptr) {
      continue;
    }
    const bool sel = (static_cast<int>(i) == itemSel_);
    const int rowY = static_cast<int>(box.y) + 44 + static_cast<int>(i) * 40;
    if (sel) {
      SDL_FRect row{box.x + 8.0f, static_cast<float>(rowY) - 4.0f, box.w - 16.0f, 34.0f};
      SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
      SDL_RenderFillRect(renderer, &row);
      SDL_SetRenderDrawColor(renderer, 230, 200, 110, 255);
      SDL_RenderRect(renderer, &row);
    }
    char cnt[48];
    std::snprintf(cnt, sizeof(cnt), " x%d", s.count);
    DrawChinese(renderer, static_cast<int>(box.x) + 24, rowY, 1.0f, it->name, 0, nullptr);
    // 数量用固定列位：按 strlen 算会因 UTF-8 汉字占 3 字节而漂移
    font.DrawText(renderer, static_cast<int>(box.x) + 250, rowY + 4, 1, cnt);
    // 效果原文（药品这类短文本；太长就跳过，别糊成一片）
    if (it->effect[0] != 0 && std::strlen(it->effect) <= 12) {
      DrawChinese(renderer, static_cast<int>(box.x) + 300, rowY, 0.85f, it->effect, 0, nullptr);
    }
  }
  // 页脚含 ASCII（Enter/Esc），必须用混排函数，纯 DrawChinese 会把英文吃掉
  DrawMixedText(renderer, font, static_cast<int>(box.x) + 16,
                static_cast<int>(box.y + 44.0f + static_cast<float>(n) * 40.0f + 14.0f), 0.85f,
                "上下选择  Enter 使用  Esc 返回");
}

void MapScene::BattleDraw(SDL_Renderer* renderer, const FontAtlas& font) {
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  // 背景：先用当前地图的场景铺底（放大 + 暗化），比纯黑底有氛围。
  // battle.ffd 里可能有真正的战斗背景图，等解出来再替换。
  bool bgDrawn = false;
  // 真战斗背景（battle.ffd 的 bgId → all_map2.tsw，640x400）优先；等比铺满高度、水平居中
  if (battleBgTex_ != nullptr) {
    // 原版战斗背景是 640x400，和标题/菜单共用同一套缩放：1.5x + 左右各 160 黑边。
    // 之前这里用 s=720/400=1.8，与敌人的 1.5 不一致，横向会错 16~56px。
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, nullptr);
    constexpr float kBattleScale = 1.5f;
    constexpr float kBattleOffX = 160.0f;
    SDL_FRect src{0.0f, 0.0f, 640.0f, 400.0f};
    SDL_FRect dst{kBattleOffX, 0.0f, 640.0f * kBattleScale, 400.0f * kBattleScale};
    SDL_RenderTexture(renderer, battleBgTex_, &src, &dst);
    bgDrawn = true;
  }
  if (!bgDrawn) {
    // 原版战斗背景只来自 battle.ffd（bgId -> all_map2.tsw eid）。
    // 拿地图图凑会画出原版没有的画面，所以缺图就保持黑底 + 报错，不回退。
    SDL_Log("battle: 没有背景图（battle.ffd 未解析到 bgId 或纹理缺失），保持黑底");
  }
  if (false && mapTexture_ != nullptr && mapW_ > 0 && mapH_ > 0) {
    const float viewMapW = static_cast<float>(kViewW) / kMapScale;
    const float viewMapH = static_cast<float>(kViewH) / kMapScale;
    float bx = posX_ - viewMapW / 2.0f;
    float by = posY_ - viewMapH / 2.0f;
    bx = std::min(std::max(bx, 0.0f), std::max(0.0f, static_cast<float>(mapW_) - viewMapW));
    by = std::min(std::max(by, 0.0f), std::max(0.0f, static_cast<float>(mapH_) - viewMapH));
    SDL_FRect src{bx, by, viewMapW, viewMapH};
    SDL_RenderTexture(renderer, mapTexture_, &src, nullptr);
    bgDrawn = true;
  }
  if (!bgDrawn) {
    SDL_SetRenderDrawColor(renderer, 14, 12, 22, 255);
    SDL_RenderFillRect(renderer, nullptr);
  }
  // 压暗 + 偏冷色调，让战斗 UI 跳出来（有真背景时轻一点，别把背景压没）
  SDL_SetRenderDrawColor(renderer, 8, 8, 20, battleBgTex_ != nullptr ? 70 : 190);
  SDL_RenderFillRect(renderer, nullptr);
  SDL_SetRenderDrawColor(renderer, 20, 18, 34, 150);
  SDL_FRect ground{0.0f, 430.0f, static_cast<float>(kViewW), static_cast<float>(kViewH) - 430.0f};
  SDL_RenderFillRect(renderer, &ground);
  SDL_SetRenderDrawColor(renderer, 90, 80, 130, 160);
  SDL_RenderLine(renderer, 0.0f, 430.0f, static_cast<float>(kViewW), 430.0f);

  // 敌人
  for (size_t i = 0; i < enemies_.size(); ++i) {
    const BattleEnemy& e = enemies_[i];
    if (!e.alive) {
      continue;
    }
    const float bw = e.boss ? 150.0f : 96.0f;
    const float bh = e.boss ? 170.0f : 110.0f;
    SDL_FRect body{e.hx - bw / 2.0f, e.hy - bh, bw, bh};
    float top = body.y;
    const bool enemyActing = (battlePhase_ == BT_ACTION);   // 敌人回合播攻击动作
    if (DrawBattleSprite(renderer, e.id - 0x8000, e.hx, e.hy, enemyActing,
                         e.boss ? 320.0f : 210.0f, e.boss ? 560.0f : 330.0f, &top)) {
      // 精灵画好了，色块不再画
    } else {
      SDL_SetRenderDrawColor(renderer, e.boss ? 120 : 80, e.boss ? 40 : 70, e.boss ? 60 : 100, 255);
      SDL_RenderFillRect(renderer, &body);
      SDL_SetRenderDrawColor(renderer, e.boss ? 230 : 150, e.boss ? 80 : 120, 90, 255);
      SDL_RenderRect(renderer, &body);
    }
    // 名字
    if (fontTex_ != nullptr) {
      DrawChinese(renderer, static_cast<int>(e.hx - 28.0f), static_cast<int>(top - 26.0f), 0.95f,
                  e.name, 0, nullptr);
    }
    // HP 条
    SDL_FRect hpBack{e.hx - 50.0f, top - 8.0f, 100.0f, 6.0f};
    SDL_SetRenderDrawColor(renderer, 40, 20, 20, 255);
    SDL_RenderFillRect(renderer, &hpBack);
    SDL_FRect hpBar{hpBack.x, hpBack.y, 100.0f * static_cast<float>(e.hp) /
                                              static_cast<float>(e.maxHp > 0 ? e.maxHp : 1), 6.0f};
    SDL_SetRenderDrawColor(renderer, 200, 70, 70, 255);
    SDL_RenderFillRect(renderer, &hpBar);
    // 状态异常
    if (!e.status.empty()) {
      std::string lab;
      for (const auto& st : e.status) {
        if (!lab.empty()) {
          lab += " ";
        }
        lab += StatusName(st.type);
      }
      DrawChinese(renderer, static_cast<int>(e.hx - 34.0f), static_cast<int>(top - 46.0f), 0.65f,
                  lab, 0, nullptr);
    }
    // 目标指示
    if (battlePhase_ == BT_TARGET && static_cast<int>(i) == targetSel_) {
      SDL_SetRenderDrawColor(renderer, 240, 210, 90, 255);
      SDL_FRect mark{body.x - 6.0f, top - 6.0f, body.w + 12.0f, (body.y + body.h) - top + 12.0f};
      SDL_RenderRect(renderer, &mark);
    }
  }

  // 玩家（左下）
  {
    // 有战斗精灵就画精灵，色块只在缺图时兜底（否则残留在人物脚下一块蓝框）
    if (!DrawBattleSprite(renderer, 1, 175.0f, 548.0f, false, 190.0f, 300.0f, nullptr)) {
      SDL_FRect me{120.0f, 432.0f, 110.0f, 130.0f};
      SDL_SetRenderDrawColor(renderer, 60, 90, 140, 255);
      SDL_RenderFillRect(renderer, &me);
      SDL_SetRenderDrawColor(renderer, 150, 190, 240, 255);
      SDL_RenderRect(renderer, &me);
    }
    if (fontTex_ != nullptr) {
      DrawChinese(renderer, 138, 330, 0.95f, "陳靖仇", 0, nullptr);
      char lv[16];
      std::snprintf(lv, sizeof(lv), "Lv%d", playerLevel_);
      font.DrawText(renderer, 214, 334, 1, lv);
    }
    // HP
    SDL_FRect hb{100.0f, 576.0f, 150.0f, 10.0f};
    SDL_SetRenderDrawColor(renderer, 40, 20, 20, 255);
    SDL_RenderFillRect(renderer, &hb);
    SDL_FRect hf{hb.x, hb.y, 150.0f * static_cast<float>(pHp_) /
                                  static_cast<float>(pMaxHp_ > 0 ? pMaxHp_ : 1), 10.0f};
    SDL_SetRenderDrawColor(renderer, 210, 80, 80, 255);
    SDL_RenderFillRect(renderer, &hf);
    // MP
    SDL_FRect mb{100.0f, 596.0f, 150.0f, 8.0f};
    SDL_SetRenderDrawColor(renderer, 20, 30, 50, 255);
    SDL_RenderFillRect(renderer, &mb);
    SDL_FRect mf{mb.x, mb.y, 150.0f * static_cast<float>(pMp_) /
                                  static_cast<float>(pMaxMp_ > 0 ? pMaxMp_ : 1), 8.0f};
    SDL_SetRenderDrawColor(renderer, 90, 160, 240, 255);
    SDL_RenderFillRect(renderer, &mf);
    char num[64];
    std::snprintf(num, sizeof(num), "HP %d/%d", pHp_, pMaxHp_);
    font.DrawText(renderer, 100, 558, 1, num);
    std::snprintf(num, sizeof(num), "MP %d/%d", pMp_, pMaxMp_);
    font.DrawText(renderer, 100, 610, 1, num);
    // 靈力（仙术消耗）
    SDL_FRect sb{100.0f, 618.0f, 150.0f, 6.0f};
    SDL_SetRenderDrawColor(renderer, 24, 20, 46, 255);
    SDL_RenderFillRect(renderer, &sb);
    SDL_FRect sf{sb.x, sb.y,
                 150.0f * static_cast<float>(pSp_) / static_cast<float>(pMaxSp_ > 0 ? pMaxSp_ : 1),
                 6.0f};
    SDL_SetRenderDrawColor(renderer, 170, 120, 230, 255);
    SDL_RenderFillRect(renderer, &sf);
    std::snprintf(num, sizeof(num), "SP %d/%d", pSp_, pMaxSp_);
    font.DrawText(renderer, 100, 626, 1, num);
    if (!pStatus_.empty()) {
      std::string lab;
      for (const auto& st : pStatus_) {
        if (!lab.empty()) {
          lab += " ";
        }
        lab += StatusName(st.type);
      }
      DrawChinese(renderer, 262, 622, 0.8f, lab, 0, nullptr);
    }
    if (defending_) {
      DrawChinese(renderer, 214, 412, 0.95f, "防御", 0, nullptr);
    }
  }

  // D03：法术特效盖在双方角色之上、UI 之下。画布中心对齐目标，不按不透明包围盒对齐。
  spellFx_.Draw(renderer);

  DrawItemMenu(renderer, font);
  DrawSpellMenu(renderer, font);
  DrawTreasureMenu(renderer, font);

  // 命令菜单（右下）
  if (battlePhase_ == BT_COMMAND) {
    SDL_FRect box{860.0f, 470.0f, 300.0f, 200.0f};
    SDL_SetRenderDrawColor(renderer, 20, 18, 28, 240);
    SDL_RenderFillRect(renderer, &box);
    SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
    SDL_RenderRect(renderer, &box);
    for (int i = 0; i < 6; ++i) {
      const bool sel = (i == cmdSel_);
      SDL_FRect row{box.x + 8.0f, box.y + 10.0f + 36.0f * i, box.w - 16.0f, 32.0f};
      if (sel) {
        SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
        SDL_RenderFillRect(renderer, &row);
        SDL_SetRenderDrawColor(renderer, 230, 200, 110, 255);
        SDL_RenderRect(renderer, &row);
      }
      if (fontTex_ != nullptr) {
        DrawChinese(renderer, static_cast<int>(row.x) + 26, static_cast<int>(row.y) + 4, 1.0f,
                    kBattleCmds[i], 0, nullptr);
      }
      if (sel) {
        font.DrawText(renderer, static_cast<int>(row.x) + 8, static_cast<int>(row.y) + 8, 1, ">");
      }
    }
  }

  // 目标选择提示
  if (battlePhase_ == BT_TARGET) {
    if (fontTex_ != nullptr) {
      DrawChinese(renderer, 880, 690, 0.9f, "左右选择目标  Enter 确认", 0, nullptr);
    }
  }

  // 伤害飘字
  for (const FloatNum& f : floatNums_) {
    char nb[24];
    std::snprintf(nb, sizeof(nb), "%d", f.val);
    const int fade = f.lifeMs > 300 ? 255 : (f.lifeMs * 255 / 300);
    // 数字用 8x8 位图字体，按生命值淡出。
    // 注意：alpha 只能加在 8x8 字体自己的纹理上（也就是 font.DrawText 的入参），
    // 绝不能改 fontTex_ —— 那是中文字模共用的纹理，改了会污染后面所有中文。
    font.DrawText(renderer, static_cast<int>(f.x), static_cast<int>(f.y), f.crit ? 3 : 2, nb,
                  static_cast<Uint8>(fade));
  }

  // 战斗日志（底部）
  int ly = 662;
  for (size_t i = 0; i < battleLog_.size(); ++i) {
    DrawMixedText(renderer, font, 330, ly + static_cast<int>(i) * 20, 0.75f, battleLog_[i]);
  }

  // 结算面板
  if (battlePhase_ == BT_RESULT || battlePhase_ == BT_OVER) {
    SDL_FRect panel{440.0f, 250.0f, 400.0f, 180.0f};
    SDL_SetRenderDrawColor(renderer, 18, 16, 24, 245);
    SDL_RenderFillRect(renderer, &panel);
    SDL_SetRenderDrawColor(renderer, 220, 190, 110, 255);
    SDL_RenderRect(renderer, &panel);
    const char* txt = battleEscaped_ ? "已逃离战斗"
                      : (pHp_ <= 0 ? "战斗失败"
                                   : "战斗胜利");
    if (fontTex_ != nullptr) {
      DrawChinese(renderer, 560, 286, 1.5f, txt, 0, nullptr);
      if (battleWon_) {
        DrawMixedText(renderer, font, 500, 360, 1.0f, "获得经验 12  金钱 8");
      }
      DrawChinese(renderer, 520, 396, 0.8f, "按 Enter 返回地图", 0, nullptr);
    }
  }
}

void MapScene::Draw(SDL_Renderer* renderer, const FontAtlas& font) {
  if (titleActive_) {
    // 标题：先把已加载的地图当底图（原版标题有自己的背景图，资源序号待定）
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (mapTexture_ != nullptr) {
      SDL_FRect dst{0.0f, 0.0f, static_cast<float>(kViewW), static_cast<float>(kViewH)};
      SDL_SetTextureAlphaMod(mapTexture_, 90);
      SDL_RenderTexture(renderer, mapTexture_, nullptr, &dst);
      SDL_SetTextureAlphaMod(mapTexture_, 255);
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 150);
    SDL_RenderFillRect(renderer, nullptr);
    DrawChinese(renderer, 470, 150, 2.4f, zhHans_ ? "天之痕" : "天之痕", 0, nullptr);
    DrawMixedText(renderer, font, 430, 216, 0.9f, "The Scar of the Sky");
    // 原版启动界面就是「起 承 轉 結」四个字（176app / biligame 攻略）：
    // 起=新开游戏 承=读取档案 轉=游戏设定 結=离开。背景 seq26，高亮是 seq32 的四帧。
    constexpr float kScale = 1.5f;
    constexpr float kOffX = 160.0f;
    SDL_FRect bd{kOffX, 0.0f, 640.0f * kScale, 480.0f * kScale};
    if (qiBg_ != nullptr) {
      SDL_RenderTexture(renderer, qiBg_, nullptr, &bd);
    } else {
      SDL_RenderClear(renderer);
    }
    // 四个字在背景图上的中心（实测列投影：x=156/269/376/478，y≈350，字高 30）
    static const float kCharX[4] = {156.0f, 269.0f, 376.0f, 478.0f};
    static const float kCharY = 350.0f;
    for (int i = 0; i < 4; ++i) {
      if (i != titleHover_) {
        continue;   // 常态只显示背景上的淡墨字，悬停才叠高亮帧
      }
      if (qiGlow_[i] == nullptr) {
        continue;
      }
      SDL_FRect dst{kOffX + (kCharX[i] - 40.0f) * kScale, (kCharY - 32.0f) * kScale,
                    80.0f * kScale, 64.0f * kScale};
      SDL_RenderTexture(renderer, qiGlow_[i], nullptr, &dst);
    }
    return;
  }
  if (BattleActive()) {
    BattleDraw(renderer, font);
    return;
  }
  float camX = 0.0f;
  float camY = 0.0f;
  ComputeCamera(&camX, &camY);
  if (mapTexture_ != nullptr && mapW_ > 0 && mapH_ > 0) {
    const float viewMapW = static_cast<float>(kViewW) / kMapScale;
    const float viewMapH = static_cast<float>(kViewH) / kMapScale;
    SDL_FRect src{camX, camY, viewMapW, viewMapH};
    SDL_RenderTexture(renderer, mapTexture_, &src, nullptr);
  }

  // Destination marker for tap-to-move.
  if (walkToActive_) {
    const float mx = (walkTargetX_ - camX) * kMapScale;
    const float my = (walkTargetY_ - camY) * kMapScale;
    SDL_SetRenderDrawColor(renderer, 220, 180, 90, 255);
    SDL_RenderLine(renderer, mx - 6, my - 6, mx + 6, my + 6);
    SDL_RenderLine(renderer, mx - 6, my + 6, mx + 6, my - 6);
  }

  // NPC 分两批：主角「身后」的先画，主角画完再画身前的
  DrawNpcs(renderer, camX, camY, posY_, true);

  const Sheet& sheet = CurrentSheet();
  if (!sheet.frames.empty()) {
    SDL_Texture* tex = sheet.frames[std::min(animFrame_, sheet.frames.size() - 1)];
    const float sx = (posX_ - camX) * kMapScale;
    const float sy = (posY_ - camY) * kMapScale;
    const int bw = sheet.bboxW > 0 ? sheet.bboxW : sheet.frameW;
    const int bh = sheet.bboxH > 0 ? sheet.bboxH : sheet.frameH;
    const float w = static_cast<float>(bw) * kMapScale;
    const float h = static_cast<float>(bh) * kMapScale;
    SDL_FRect src{static_cast<float>(sheet.bboxX), static_cast<float>(sheet.bboxY),
                  static_cast<float>(bw), static_cast<float>(bh)};
    SDL_FRect dst{sx - w / 2.0f, sy - h, w, h};
    if (sheet.flip) {
      SDL_RenderTextureRotated(renderer, tex, &src, &dst, 0.0, nullptr, SDL_FLIP_HORIZONTAL);
    } else {
      SDL_RenderTexture(renderer, tex, &src, &dst);
    }
  }
  DrawNpcs(renderer, camX, camY, posY_, false);
  // 物件遮挡：暂时关闭 —— 第一版「重贴矩形」会把人物整块盖住、把树冠切成硬边，
  // 因为物件图不是矩形而是带 alpha 的 RLE 帧（H+0x18 objtab → 16bpp RLE，透明靠跳过像素）。
  // 正确做法是解码物件图当精灵按 y1 排序绘制，见 tools/research/newpal-rebirth 的 decode_rle。
  // DrawPlacementCovers(renderer, camX, camY);

  font.DrawText(renderer, 24, 16, 2, "TianZhiHen map scene");
  char buf[200];
  std::snprintf(buf, sizeof(buf), "map: id=%d %s %dx%d", mapId_, mapName_.c_str(), mapW_, mapH_);
  font.DrawText(renderer, 24, 56, 1, buf);
  std::snprintf(buf, sizeof(buf), "pos: (%.0f, %.0f)  dir: %s  moving: %d", posX_, posY_,
                DirName(dir_), moving_ ? 1 : 0);
  font.DrawText(renderer, 24, 72, 1, buf);
  {
    int ww = 0, wh = 0;
    SDL_Window* win = renderer_ != nullptr ? SDL_GetRenderWindow(renderer_) : nullptr;
    if (win != nullptr) {
      SDL_GetWindowSize(win, &ww, &wh);
    }
    char wbuf[96];
    std::snprintf(wbuf, sizeof(wbuf), "tap/drag: walk  keys: WASD  Esc: quit  sdlwin=%dx%d", ww, wh);
    font.DrawText(renderer, 24, 88, 1, wbuf);
  }

  if (!musicLabel_.empty()) {
    char mbuf[128];
    std::snprintf(mbuf, sizeof(mbuf), "bgm: %s", musicLabel_.c_str());
    font.DrawText(renderer, 24, 104, 1, mbuf);
  }
  const MapGoto* g = FirstGotoFor(mapId_);
  if (g != nullptr) {
    char gbuf[128];
    std::snprintf(gbuf, sizeof(gbuf), "script goto: map %d (%d,%d)", g->to, g->gx, g->gy);
    font.DrawText(renderer, 24, 120, 1, gbuf);
  }

  // 右上角「NEXT MAP」按钮（点击切下一张图，供浏览/对照）
  SDL_FRect btn{kViewW - 132.0f, 12.0f, 120.0f, 46.0f};
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(renderer, 30, 44, 70, 220);
  SDL_RenderFillRect(renderer, &btn);
  SDL_SetRenderDrawColor(renderer, 90, 130, 200, 255);
  SDL_RenderRect(renderer, &btn);
  font.DrawText(renderer, static_cast<int>(btn.x) + 14, static_cast<int>(btn.y) + 14, 1, "NEXT MAP >");

  if (gateMs_ > 0) {
    font.DrawText(renderer, 500, 300, 2, "path blocked by story");
  }

  // 繁/简切换提示：右上角 NEXT MAP 按钮下方，2 秒后消失
  if (zhToastMs_ > 0 && fontTex_ != nullptr) {
    DrawChinese(renderer, static_cast<int>(kViewW) - 128, 68, 1.1f,
                zhHans_ ? "简体" : "繁體", 0, nullptr);
  }

  if (ani_.IsPlaying()) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, nullptr);
    ani_.Draw(renderer, kViewW, kViewH);
  }
  if (bik_.IsPlaying()) {
    // 过场电影：先铺黑底再等比居中（BinkPlayer::Draw 内部已经 letterbox，
    // 黑底是为了让 640x480 -> 960x720 两侧的 160px 是纯黑而不是地图）
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, nullptr);
    bik_.Draw(renderer, kViewW, kViewH);
  }

  if (menuOpen_) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 175);
    SDL_RenderFillRect(renderer, nullptr);
    // 版式按 menu_probe 的规格：大面板（原版 640x480 时代的面板放大到 1280x720）
    SDL_FRect panel{88.0f, 52.0f, 1104.0f, 616.0f};
    SDL_SetRenderDrawColor(renderer, 26, 22, 18, 246);
    SDL_RenderFillRect(renderer, &panel);
    SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
    SDL_RenderRect(renderer, &panel);
    if (fontTex_ != nullptr) {
      DrawChinese(renderer, 114, 70, 1.5f, zhHans_ ? "菜单" : "選單", 0, nullptr);
    }
    // 左侧竖排页签
    // 原版 5 个菜单页（swdMenuProp/Equip/Magic/Bottle/Book）+ 第 6 页「系統」。
    // 这里的 6 格对应：物品/裝備/奇術/煉妖壺/符鬼/圖鑑（符鬼在原版是独立画面，我们给它一个入口）。
    static const char* kTabsTrad[6] = {"物品", "裝備", "奇術", "煉妖", "符鬼", "天書"};
    static const char* kTabsHans[6] = {"物品", "装备", "奇术", "炼妖", "符鬼", "天书"};
    const char* const* tabsZh = zhHans_ ? kTabsHans : kTabsTrad;
    constexpr int kTabCount = 6;   // 原版主菜单就是 6 页
    const int tabX = 114;
    const int tabY0 = 140;
    const int tabStep = 52;
    for (int i = 0; i < kTabCount; ++i) {
      const bool sel = (i == menuTab_);
      SDL_FRect tab{static_cast<float>(tabX) - 12.0f, static_cast<float>(tabY0 + i * tabStep) - 8.0f,
                    150.0f, 42.0f};
      if (sel) {
        SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
        SDL_RenderFillRect(renderer, &tab);
        SDL_SetRenderDrawColor(renderer, 220, 190, 110, 255);
        SDL_RenderRect(renderer, &tab);
      }
      if (fontTex_ != nullptr) {
        DrawChinese(renderer, tabX, tabY0 + i * tabStep, 1.2f, tabsZh[i], 0, nullptr);
      }
    }
    // 内容区：左列表 + 右详情
    SDL_FRect content{280.0f, 120.0f, 884.0f, 470.0f};
    SDL_SetRenderDrawColor(renderer, 18, 16, 14, 225);
    SDL_RenderFillRect(renderer, &content);
    SDL_SetRenderDrawColor(renderer, 90, 76, 50, 255);
    SDL_RenderRect(renderer, &content);
    // 原版九宫面板（seq 39，中心透明 → 叠在底色/内容之上只出边框纹理）
    DrawNinePatch(renderer, 39, panel, 16.0f, 1.5f);
    if (fontTex_ != nullptr) {
      // 記載子视图里标题改成「神魔異事錄」，别让 159 条怪物挂在「天書」名下
      const char* headText = (menuTab_ == 6 || (menuTab_ == 5 && menuBook_))
                                 ? (zhHans_ ? "神魔异事录" : "神魔異事錄")
                                 : tabsZh[menuTab_];
      DrawChinese(renderer, static_cast<int>(content.x) + 16, static_cast<int>(content.y) + 8, 1.1f,
                  headText, 0, nullptr);
      const int rows = MenuRowCount();
      const int kVisible = 11;
      const int rowH = 32;
      const int listY = static_cast<int>(content.y) + 44;
      if (rows == 0) {
        const char* msg = (zhHans_ ? "空" : "空");
        DrawChinese(renderer, static_cast<int>(content.x) + 16, listY, 1.0f, msg, 0, nullptr);
      } else {
        const int first = std::max(0, std::min(menuScroll_, std::max(0, rows - kVisible)));
        for (int k = 0; k < kVisible && first + k < rows; ++k) {
          std::string c1, c2, c3;
          if (!MenuRowAt(first + k, &c1, &c2, &c3)) {
            continue;
          }
          const bool sel = (first + k == menuScroll_);
          const int ry = listY + k * rowH;
          if (sel) {
            SDL_FRect line{content.x + 8.0f, static_cast<float>(ry) - 4.0f, 560.0f, 28.0f};
            SDL_SetRenderDrawColor(renderer, 70, 56, 28, 255);
            SDL_RenderFillRect(renderer, &line);
          }
          if (menuTab_ == 0) {
            SDL_Texture* icon = ItemIcon(tzh::kCompiledItems[first + k].effectId);
            if (icon != nullptr) {
              SDL_FRect idst{content.x + 14.0f, static_cast<float>(ry) - 8.0f, 22.0f, 40.0f};
              SDL_RenderTexture(renderer, icon, nullptr, &idst);
            }
          } else if (((menuTab_ == 5 && menuBook_) || menuTab_ == 6) &&
                     first + k < tzh::kBestiaryRowCount) {
            // 神魔異事錄：画怪物立绘（原版图鉴就是靠这几张像认怪的）
            SDL_Texture* icon = MonIcon(tzh::kBestiaryRows[first + k].recId);
            if (icon != nullptr) {
              // 行首小像：34x48（原来 26x36 太糊，认不出是谁）
              SDL_FRect idst{content.x + 12.0f, static_cast<float>(ry) - 12.0f, 30.0f, 42.0f};
              SDL_RenderTexture(renderer, icon, nullptr, &idst);
            }
          }
          DrawChinese(renderer,
                      static_cast<int>(content.x) +
                          ((menuTab_ == 0) ? 46
                                           : (((menuTab_ == 5 && menuBook_) || menuTab_ == 6) ? 58 : 16)),
                      ry, 0.95f, c1, 0, nullptr);
          if (!c2.empty()) {
            DrawMixedText(renderer, font, static_cast<int>(content.x) + 420, ry + 2, 0.85f, c2);
          }
        }
        // 页码
        char pg[48];
        std::snprintf(pg, sizeof(pg), "%d-%d / %d", first + 1,
                      std::min(first + kVisible, rows), rows);
        font.DrawText(renderer, static_cast<int>(content.x) + 500, static_cast<int>(content.y) + 14,
                      1, pg);
        // 右侧详情：选中行的名称/数值/说明
        std::string d1, d2, d3;
        if (MenuRowAt(std::min(menuScroll_, rows - 1), &d1, &d2, &d3)) {
          const int dx = static_cast<int>(content.x) + 600;
          const bool bookView = (menuTab_ == 6) || (menuTab_ == 5 && menuBook_);
          if (bookView && menuScroll_ >= 0 && menuScroll_ < tzh::kBestiaryRowCount) {
            // 图鉴的大立绘：原版就是一张 120x220 的像，这里放到右栏右侧 130x240
            SDL_Texture* big = MonIcon(tzh::kBestiaryRows[menuScroll_].recId);
            if (big == nullptr) {
              // 这 8 只（丁格/刑天/怒意鮫精/惡虎魔魅/青瘧鬼/森林乾麑子/邪屍骷髏/火蝠魚精）
              // 在 all_char.tsw 里连 36/59 号槽都没有，别空着让人以为坏了。
              SDL_SetRenderDrawColor(renderer, 10, 9, 8, 200);
              SDL_FRect bg{content.x + 742.0f, static_cast<float>(listY) + 18.0f, 112.0f, 196.0f};
              SDL_RenderFillRect(renderer, &bg);
              SDL_SetRenderDrawColor(renderer, 70, 60, 40, 255);
              SDL_RenderRect(renderer, &bg);
              DrawMixedText(renderer, font, static_cast<int>(content.x) + 752,
                            static_cast<int>(listY) + 96, 0.8f,
                            zhHans_ ? "无立绘" : "無立繪");
            }
            if (big != nullptr) {
              SDL_SetRenderDrawColor(renderer, 10, 9, 8, 220);
              SDL_FRect bg{content.x + 742.0f, static_cast<float>(listY) + 18.0f, 112.0f, 196.0f};
              SDL_RenderFillRect(renderer, &bg);
              SDL_SetRenderDrawColor(renderer, 90, 76, 50, 255);
              SDL_RenderRect(renderer, &bg);
              SDL_FRect bdst{content.x + 748.0f, static_cast<float>(listY) + 23.0f, 100.0f, 185.0f};
              SDL_RenderTexture(renderer, big, nullptr, &bdst);
            }
          }
          DrawChinese(renderer, dx, listY, 1.0f, d1, 0, nullptr);
          if (!d2.empty()) {
            DrawMixedText(renderer, font, dx, listY + 34, 0.9f, d2);
          }
          if (!d3.empty()) {
            // 说明文字自动折行（面板宽约 250px，0.7 倍字宽约 17px → 每行 14 个汉字）
            // 图鉴页右栏被立绘占了 ~150px，正文收窄到 8 个汉字一行
            const size_t perLine = bookView ? 9 : 14;
            int line = 0;
            size_t pos = 0;
            while (pos <= d3.size() && line < 9) {
              size_t nl = d3.find('\n', pos);
              if (nl == std::string::npos) {
                nl = d3.size();
              }
              std::string para = d3.substr(pos, nl - pos);
              size_t i = 0;
              while (i < para.size() && line < 9) {
                const size_t n = std::min(perLine, para.size() - i);
                DrawMixedText(renderer, font, dx, listY + 70 + line * 26, 0.7f,
                              para.substr(i, n));
                i += n;
                ++line;
              }
              if (nl >= d3.size()) {
                break;
              }
              pos = nl + 1;
            }
          }
        }
      }
    }
    if (menuMsgMs_ > 0 && !menuMsg_.empty() && fontTex_ != nullptr) {
      DrawMixedText(renderer, font, 320, 596, 0.95f, menuMsg_);
    }
    font.DrawText(renderer, 114, 630, 1,
                  "1-7 tab   W/S scroll   Enter: equip / open   T: trad/hans   Esc: back");
  }

  if (!talkLines_.empty()) {
    SDL_FRect box{40.0f, kViewH - 190.0f, kViewW - 80.0f, 160.0f};
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 12, 10, 8, 225);
    SDL_RenderFillRect(renderer, &box);
    SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
    SDL_RenderRect(renderer, &box);
    DrawNinePatch(renderer, 110, box, 16.0f, 1.5f);   // 原版对话皮肤
    const int total = static_cast<int>(talkLines_.size());
    // 诊断：确认绘制时的实际状态（前 8 次）
    if (fontTex_ != nullptr && talkLine_ < total) {
      int used = 0;
      DrawChinese(renderer, static_cast<int>(box.x) + 24, static_cast<int>(box.y) + 26, 1.4f,
                  talkLines_[talkLine_], static_cast<int>(box.w) - 48, &used);
    } else if (talkLine_ < total) {
      font.DrawText(renderer, static_cast<int>(box.x) + 20, static_cast<int>(box.y) + 52, 2,
                    talkLines_[talkLine_]);
    }
    char foot[80];
    std::snprintf(foot, sizeof(foot), "%d/%d  [Space] next", talkLine_ + 1, total);
    font.DrawText(renderer, static_cast<int>(box.x) + 20, static_cast<int>(box.y + box.h) - 26, 1, foot);
  }

  // 对话选项框：画在对话框上方
  if (!talkChoices_.empty()) {
    const int n = static_cast<int>(talkChoices_.size());
    const float rowH = 46.0f;
    const float w2 = 420.0f;
    SDL_FRect cbox{kViewW / 2.0f - w2 / 2.0f, kViewH - 210.0f - rowH * n, w2, rowH * n + 16.0f};
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 14, 12, 10, 232);
    SDL_RenderFillRect(renderer, &cbox);
    SDL_SetRenderDrawColor(renderer, 200, 170, 90, 255);
    SDL_RenderRect(renderer, &cbox);
    for (int i = 0; i < n; ++i) {
      const bool sel = (i == talkChoiceSel_);
      SDL_FRect row{cbox.x + 6.0f, cbox.y + 8.0f + rowH * i, cbox.w - 12.0f, rowH - 4.0f};
      if (sel) {
        SDL_SetRenderDrawColor(renderer, 90, 70, 34, 255);
        SDL_RenderFillRect(renderer, &row);
        SDL_SetRenderDrawColor(renderer, 220, 190, 110, 255);
        SDL_RenderRect(renderer, &row);
      }
      if (fontTex_ != nullptr) {
        DrawChinese(renderer, static_cast<int>(row.x) + 14, static_cast<int>(row.y) + 10, 1.15f,
                    talkChoices_[i], static_cast<int>(row.w) - 28, nullptr);
      } else {
        font.DrawText(renderer, static_cast<int>(row.x) + 14, static_cast<int>(row.y) + 12, 2,
                      talkChoices_[i]);
      }
      if (sel) {
        // 选中标记 ▶
        font.DrawText(renderer, static_cast<int>(row.x) + 2, static_cast<int>(row.y) + 12, 1, ">");
      }
    }
  }

  if (fade_ > 0.0f) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    const int alpha = static_cast<int>(std::min(255.0f, fade_ * 255.0f));
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, static_cast<Uint8>(alpha));
    SDL_RenderFillRect(renderer, nullptr);
  }
}

// 右上角：按地图 id 顺序切到下一张（1..72），只为浏览/验证，不写存档
void MapScene::NextMap() {
  int next = mapId_ + 1;
  for (int i = 0; i < 700; ++i) {
    if (next > 603) {
      next = 1;
    }
    if (IndexByMapId(next) >= 0) {
      break;
    }
    next += 1;
  }
  SDL_Log("mapscene: browse -> map %d", next);
  LoadMapById(next, 20.0f, 20.0f);
}

void MapScene::GotoMap(int mapId, float gridX, float gridY) {
  if (fadeState_ != 0) {
    return;
  }
  pendingMapId_ = mapId;
  pendingGx_ = gridX;
  pendingGy_ = gridY;
  fadeState_ = 1;
  SDL_Log("mapscene: goto map id=%d grid=(%.1f,%.1f) from id=%d", mapId, gridX, gridY, mapId_);
}

// maplinks.txt: "<from> <gx0> <gy0> <gx1> <gy1> <to> <tx> <ty>" per line, grid units.
void MapScene::LoadLinks(const std::string& gameDir) {
  links_.clear();
  const std::string path = FindFileCi(gameDir, "maplinks.txt");
  if (path.empty()) {
    // Fall back to the table compiled in from tools/maplinks.txt.
    for (int i = 0; i < kCompiledMapLinkCount; ++i) {
      const CompiledMapLink& c = kCompiledMapLinks[i];
      MapLink link;
      link.from = c.from;
      link.gx0 = c.gx0;
      link.gy0 = c.gy0;
      link.gx1 = c.gx1;
      link.gy1 = c.gy1;
      link.to = c.to;
      link.tx = c.tx;
      link.ty = c.ty;
      links_.push_back(link);
    }
    SDL_Log("mapscene: %zu compiled map links (no maplinks.txt)", links_.size());
    return;
  }
  FILE* f = std::fopen(path.c_str(), "r");
  if (f == nullptr) {
    SDL_Log("mapscene: maplinks.txt open failed");
    return;
  }
  char line[256];
  while (std::fgets(line, sizeof(line), f) != nullptr) {
    if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
      continue;
    }
    MapLink link;
    if (std::sscanf(line, "%d %f %f %f %f %d %f %f", &link.from, &link.gx0, &link.gy0, &link.gx1,
                    &link.gy1, &link.to, &link.tx, &link.ty) == 8) {
      links_.push_back(link);
    }
  }
  std::fclose(f);
  linkInside_.assign(links_.size(), 0);
  SDL_Log("mapscene: %zu map links loaded", links_.size());
}

// 这个 link 矩形里有没有「至少一个可站的原版格」？没有 = 纯实心出口。
// 原版数据里有 15 条 link 的矩形整个落在 bit30 实心格上（出口画在墙里），
// 删掉 ±2 放行区后它们永远踩不到；CheckTriggers 对这类 link 只把「触发圈」外扩 1 格。
bool MapScene::LinkHasWalkableCell(const MapLink& l) const {
  if (solidBits_.empty() || solidW_ <= 0 || solidH_ <= 0) {
    return true;   // 网格缺失（fail-closed）时不启用外扩：整图本来就不可走
  }
  const int x0 = std::max(0, static_cast<int>(std::floor(l.gx0)));
  const int y0 = std::max(0, static_cast<int>(std::floor(l.gy0)));
  const int x1 = std::min(solidW_ - 1, static_cast<int>(std::floor(l.gx1)));
  const int y1 = std::min(solidH_ - 1, static_cast<int>(std::floor(l.gy1)));
  for (int cy = y0; cy <= y1; ++cy) {
    for (int cx = x0; cx <= x1; ++cx) {
      if (CanStandCell(cx, cy)) {
        return true;
      }
    }
  }
  return false;
}

void MapScene::RefreshLinkInside() {
  const float gx = posX_ / cellW_;
  const float gy = posY_ / cellH_;
  linkInside_.assign(links_.size(), 0);
  linkSolidOnly_.assign(links_.size(), 0);
  for (size_t i = 0; i < links_.size(); ++i) {
    const MapLink& l = links_[i];
    if (l.from != mapId_) {
      continue;
    }
    linkSolidOnly_[i] = LinkHasWalkableCell(l) ? 0 : 1;
    bool inside = gx >= l.gx0 && gx <= l.gx1 && gy >= l.gy0 && gy <= l.gy1;
    // 纯实心出口的触发圈也是外扩 1 格：出生/传送正好落在圈里时先锁存，
    // 否则落地第一帧就会被 MapLinks 兜底弹走（和区域 rid 的出生锁存同一个道理）。
    if (!inside && linkSolidOnly_[i]) {
      inside = gx >= l.gx0 - 1.0f && gx <= l.gx1 + 1.0f &&
               gy >= l.gy0 - 1.0f && gy <= l.gy1 + 1.0f;
    }
    linkInside_[i] = inside ? 1 : 0;
  }
}

// D43：区域踩格判定。原版每帧读脚下格子低 8 位 rid，rid 变化且非 0 就执行该区域脚本。
// 返回 true = 这一格由区域表接管：CheckTriggers 不要再拿 MapLinks 的出口逻辑去二次触发。
// 锁存键是 (mapId_, rid)，不是 scriptId —— 同图两个区域可能共用一个脚本（map16 rid1/rid6）。
bool MapScene::CheckRegionTrigger() {
  if (mapId_ == 0) {
    return false;
  }
  const int rid = RegionRidAt(posX_, posY_);
  if (rid == 0) {
    lastRid_ = 0;   // 离开所有区域：允许下次再踏入同一个区域时重新触发
    return false;
  }
  const tzh::MapRegionScript* rs = tzh::FindRegionScript(mapId_, rid);
  if (rs == nullptr || rs->scriptId <= 0) {
    // 有 rid 但区域表里没有可用脚本（死记录/数据缺口）：交给 MapLinks 兜底
    return false;
  }
  if (rid == lastRid_) {
    return true;    // 已经在这个区域里：不重复跑脚本，也不让 MapLinks 再触发
  }
  lastRid_ = rid;
  SDL_Log("mapscene: region trigger map=%d rid=%d script=%d grid=(%.1f,%.1f)", mapId_, rid,
          rs->scriptId, posX_ / cellW_, posY_ / cellH_);
  // 区域脚本就是原版的「出口/闸门/事件」脚本；里面若有 0x1B，换图目标由脚本决定。
  RunNpcScript(rs->scriptId);
  return true;
}

void MapScene::CheckTriggers() {
  if (mapId_ == 0) {
    return;
  }
  // ---- 1) 区域踩格（最高优先：它是「地面」语义）----
  if (CheckRegionTrigger()) {
    return;
  }
  // ---- 2) MapLinks：只用来探测「这一格是不是出口」----
  // 正常出口靠脚下格 rid 触发区域脚本（D43/D42）。只有这条 link 矩形里完全没有
  // 带脚本的区域格时，才回退到旧的 MapLinks.to 传送（命中率仅 25.7%，必须打 WARN）。
  // 这是删掉「出口 ±2 格放行区」后，给「踩得到但区域表没数据」的出口留的兜底。
  if (links_.empty()) {
    return;
  }
  // 矩形内是否存在「有脚本的 rid」：有就说明这张图的出口由区域表接管，
  // 不允许从矩形里的非 rid 格用 MapLinks 绕过区域脚本（例如 map8 的 6026 闸门）。
  auto linkHasRegionScript = [&](const MapLink& l) -> bool {
    if (regionId_.empty() || solidW_ <= 0 || solidH_ <= 0) {
      return false;
    }
    const int x0 = std::max(0, static_cast<int>(std::floor(l.gx0)));
    const int y0 = std::max(0, static_cast<int>(std::floor(l.gy0)));
    const int x1 = std::min(solidW_ - 1, static_cast<int>(std::floor(l.gx1)));
    const int y1 = std::min(solidH_ - 1, static_cast<int>(std::floor(l.gy1)));
    if (x0 > x1 || y0 > y1) {
      return false;
    }
    bool seen[256] = {false};
    for (int cy = y0; cy <= y1; ++cy) {
      const size_t row = static_cast<size_t>(cy) * static_cast<size_t>(solidW_);
      for (int cx = x0; cx <= x1; ++cx) {
        // 只有「站得住」的 rid 格才可能触发区域脚本；rid 画在实心格上（原版数据里有，
        // 例如 map12 rid2 的洞口 6 格全是 bit30）不能算这个出口被区域表接管。
        if (!CanStandCell(cx, cy)) {
          continue;
        }
        const int rid2 = regionId_[row + static_cast<size_t>(cx)];
        if (rid2 != 0) {
          seen[rid2] = true;
        }
      }
    }
    for (int rid2 = 1; rid2 < 256; ++rid2) {
      if (seen[rid2] && tzh::FindRegionScript(mapId_, rid2) != nullptr) {
        return true;
      }
    }
    return false;
  };
  const float gx = posX_ / cellW_;
  const float gy = posY_ / cellH_;
  if (linkInside_.size() != links_.size()) {
    linkInside_.assign(links_.size(), 0);
  }
  if (linkSolidOnly_.size() != links_.size()) {
    linkSolidOnly_.assign(links_.size(), 0);
  }
  for (size_t i = 0; i < links_.size(); ++i) {
    const MapLink& l = links_[i];
    if (l.from != mapId_) {
      continue;
    }
    const bool solidOnly = linkSolidOnly_[i] != 0;
    bool inside = gx >= l.gx0 && gx <= l.gx1 && gy >= l.gy0 && gy <= l.gy1;
    // 纯实心出口（矩形内一个可站格都没有）：把触发圈外扩 1 格，从相邻的可走格触发。
    // 只扩「触发」不放行实心格——删掉 ±2 放行区后这是 15 条老出口唯一的活路。
    if (!inside && solidOnly) {
      inside = gx >= l.gx0 - 1.0f && gx <= l.gx1 + 1.0f &&
               gy >= l.gy0 - 1.0f && gy <= l.gy1 + 1.0f;
    }
    const bool wasInside = linkInside_[i] != 0;
    linkInside_[i] = inside ? 1 : 0;
    if (!inside || wasInside) {
      continue;
    }
    // 进图落在出口格时 lastRid_ 已被 LoadMapById 锁存，上面不会触发；这里补一次
    // 「区域脚本接管」的机会，避免出生在出口上就永远走不了。
    const int rid = RegionRidAt(posX_, posY_);
    const tzh::MapRegionScript* rs = (rid != 0) ? tzh::FindRegionScript(mapId_, rid) : nullptr;
    if (rs != nullptr && rs->scriptId > 0) {
      if (rid != lastRid_) {
        lastRid_ = rid;
        SDL_Log("mapscene: region trigger map=%d rid=%d script=%d grid=(%.1f,%.1f) (via link)",
                mapId_, rid, rs->scriptId, gx, gy);
        RunNpcScript(rs->scriptId);
      }
      return;
    }
    // 出口格没有可用区域脚本：只有整条 link 都不是区域驱动时才回退到 MapLinks.to。
    // 目标图/落点来自 MapLinks（与原版脚本 0x1B 只有 25.7% 一致），所以一定打 WARN。
    if (linkHasRegionScript(l)) {
      SDL_Log("mapscene: WARN exit at non-region cell map=%d grid=(%.1f,%.1f) rid=%d "
              "（该 link 由区域表接管，请走到 rid 格触发）",
              mapId_, gx, gy, rid);
      return;
    }
    if (l.to > 0) {
      if (solidOnly) {
        SDL_Log("mapscene: WARN solid-only exit map=%d grid=(%.1f,%.1f) link=(%.0f,%.0f)-(%.0f,%.0f) "
                "-> 从相邻格触发 fallback MapLinks.to=%d（矩形内无可站格；只扩触发不放行实心格）",
                mapId_, gx, gy, l.gx0, l.gy0, l.gx1, l.gy1, l.to);
      } else {
        SDL_Log("mapscene: WARN exit without region script map=%d grid=(%.1f,%.1f) rid=%d "
                "-> fallback MapLinks.to=%d grid=(%.1f,%.1f) (D42 可信度 25.7%%, 仅兜底)",
                mapId_, gx, gy, rid, l.to, l.tx, l.ty);
      }
      GotoMap(l.to, l.tx, l.ty);
    } else {
      SDL_Log("mapscene: WARN exit without region script map=%d grid=(%.1f,%.1f) rid=%d "
              "link.to=0 ignored (story gate)", mapId_, gx, gy, rid);
    }
    return;
  }
}

// 续玩：把「当前地图 + 脚下坐标」写到应用私有目录，下次启动直接回到这里
void MapScene::LoadSaveState() {
  using namespace xyj::save;
  // ---- 先试 v5（结构化 + 8192 位旗标）----
  if (!savePath_.empty()) {
    const std::string v5Path = savePath_ + ".v5";
    SaveV5 sv{};
    if (SaveV5Read(v5Path, &sv)) {
      mapId_ = static_cast<int>(sv.header.scene);
      posX_ = static_cast<float>(sv.header.x);
      posY_ = static_cast<float>(sv.header.y);
      dir_ = static_cast<int>(sv.header.facing);
      zhHans_ = sv.header.zhHans != 0;
      std::memcpy(storyFlags_, sv.flags, sizeof(storyFlags_));
      partyIds_.clear();
      for (uint32_t i = 0; i < sv.header.partyCount && i < kPartyCount; ++i) {
        if (sv.party[i].inParty != 0) {
          partyIds_.push_back(static_cast<int>(sv.party[i].charId));
        }
      }
      inv_.clear();
      for (uint32_t i = 0; i < sv.header.invCount && i < kInvCapacity; ++i) {
        if (sv.inventory[i].itemId != 0) {
          inv_.push_back(InvSlot{static_cast<int>(sv.inventory[i].itemId),
                                 static_cast<int>(sv.inventory[i].count)});
        }
      }
      std::memcpy(ghostRaw_, sv.ghost, sizeof(ghostRaw_));
      ghostRawValid_ = true;
      SDL_Log("save: v5 读取成功 map=%d pos=(%.0f,%.0f) party=%zu inv=%zu flags3701=%d",
              mapId_, posX_, posY_, partyIds_.size(), inv_.size(), FlagGet(3701) ? 1 : 0);
      return;
    }
    if (SaveV5LastError() != nullptr && SaveV5LastError()[0] != 0) {
      SDL_Log("save: v5 不可用（%s），回退 v4 save.txt", SaveV5LastError());
    }
  }

  if (savePath_.empty()) {
    return;
  }
  FILE* f = std::fopen(savePath_.c_str(), "r");
  if (f == nullptr) {
    SDL_Log("save: none");
    return;
  }
  char line[256] = {0};
  if (std::fgets(line, sizeof(line), f) == nullptr) {
    std::fclose(f);
    SDL_Log("save: empty");
    return;
  }
  // v3：行式 key value，未知键忽略、缺失键用默认——以后加剧情/队伍/物品字段不用改解析
  if (std::strncmp(line, "v3", 2) == 0 || std::strncmp(line, "v4", 2) == 0) {
    int mapId = 0;
    float px = 0.0f;
    float py = 0.0f;
    int dir = -1;
    while (std::fgets(line, sizeof(line), f) != nullptr) {
      char* key = line;
      while (*key == ' ' || *key == '\t') {
        ++key;
      }
      char* p = key;
      while (*p != 0 && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
        ++p;
      }
      const char sep = *p;
      *p = 0;
      const char* val = p + 1;
      if (sep == 0) {
        continue;  // 没有值：预留键（如空的 party）
      }
      if (std::strcmp(key, "map") == 0) {
        std::sscanf(val, "%d", &mapId);
      } else if (std::strcmp(key, "pos") == 0) {
        std::sscanf(val, "%f %f", &px, &py);
      } else if (std::strcmp(key, "dir") == 0) {
        std::sscanf(val, "%d", &dir);
      } else if (std::strcmp(key, "zh") == 0) {
        // 繁简以 files/zh.txt 为准（那是玩家主动切换的偏好），存档里的 zh 只做兼容读取
        (void)val;
      } else if (std::strcmp(key, "equip") == 0) {
        // 7 个槽位，-1 表示空
        int slot = 0;
        const char* q = val;
        while (slot < 7 && *q != 0) {
          while (*q == ' ' || *q == '\t') {
            ++q;
          }
          int id = 0;
          bool neg = false;
          if (*q == '-') {
            neg = true;
            ++q;
          }
          bool got = false;
          while (*q >= '0' && *q <= '9') {
            id = id * 10 + (*q - '0');
            ++q;
            got = true;
          }
          equipIds_[slot++] = (got && !neg) ? id : -1;
        }
      } else if (std::strcmp(key, "inv") == 0) {
        // 形如 67:4 96:2
        inv_.clear();
        const char* q = val;
        while (*q != 0) {
          while (*q == ' ' || *q == '\t' || *q == ',') {
            ++q;
          }
          int id = 0;
          bool got = false;
          while (*q >= '0' && *q <= '9') {
            id = id * 10 + (*q - '0');
            ++q;
            got = true;
          }
          if (*q == ':') {
            ++q;
          }
          int cnt = 0;
          while (*q >= '0' && *q <= '9') {
            cnt = cnt * 10 + (*q - '0');
            ++q;
            got = true;
          }
          if (got && id > 0 && cnt > 0) {
            inv_.push_back({id, cnt});
          }
          while (*q != 0 && *q != ' ') {
            ++q;
          }
        }
      } else if (std::strcmp(key, "flags") == 0) {
        // 剧情标志位：等 W43 解出存储位置后再接
        unsigned int legacy = 0;
        std::sscanf(val, "%u", &legacy);
        for (int bit = 0; bit < 32; ++bit) {
          if ((legacy >> bit) & 1u) {
            FlagSet(bit, true);
          }
        }
      } else if (std::strcmp(key, "party") == 0) {
        // 队伍成员 id 列表（逗号分隔）：等队伍系统落地后填
        partyIds_.clear();
        std::string sv(val);
        size_t i = 0;
        while (i < sv.size()) {
          while (i < sv.size() && (sv[i] == ' ' || sv[i] == ',')) {
            ++i;
          }
          int id = 0;
          bool got = false;
          while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            id = id * 10 + (sv[i] - '0');
            ++i;
            got = true;
          }
          if (got) {
            partyIds_.push_back(id);
          }
        }
      }
    }
    std::fclose(f);
    if (mapId > 0 && LoadMapById(mapId, px, py)) {
      if (dir >= 0 && dir < 8) {
        dir_ = dir;
      }
      SDL_Log("save: resumed(v3) map=%d grid=(%.1f,%.1f) dir=%s flags=%u party=%zu", mapId, px, py,
              DirName(dir_), LegacyFlagWord(), partyIds_.size());
    } else {
      LoadMapById(8, 40.0f, 15.0f);
    }
    return;
  }

  // v2 / 更老格式：单行
  int mapId = 0;
  float px = 0.0f;
  float py = 0.0f;
  if (std::strncmp(line, "v2", 2) == 0) {
    const char* rest = line + 2;
    if (std::sscanf(rest, "%d %f %f", &mapId, &px, &py) == 3) {
      std::fclose(f);
      if (mapId > 0 && LoadMapById(mapId, px, py)) {
        SDL_Log("save: resumed map=%d grid=(%.1f,%.1f)", mapId, px, py);
      } else {
        LoadMapById(8, 40.0f, 15.0f);
      }
      return;
    }
  }
  if (std::sscanf(line, "%d %f %f", &mapId, &px, &py) == 3) {  // 老格式：像素
    px /= 8.0f;
    py /= 8.0f;
  }
  std::fclose(f);
  if (mapId <= 0) {
    SDL_Log("save: unreadable");
    return;
  }
  if (LoadMapById(mapId, px / kGridToMap, py / kGridToMap)) {
    SDL_Log("save: resumed map=%d pos=(%.0f,%.0f)", mapId, posX_, posY_);
  } else {
    LoadMapById(8, 40.0f, 15.0f);
  }
}

void MapScene::SaveState() const {
  using namespace xyj::save;
  if (savePath_.empty() || mapId_ <= 0) {
    return;
  }
  FILE* f = std::fopen(savePath_.c_str(), "w");
  if (f == nullptr) {
    return;
  }
  // v3：行式 key value，后续加字段只加一行，老存档（v2）仍可读
  std::fprintf(f, "v4\n");
  std::fprintf(f, "map %d\n", mapId_);
  std::fprintf(f, "pos %.4f %.4f\n", posX_ / cellW_, posY_ / cellH_);
  std::fprintf(f, "dir %d\n", dir_);
  std::fprintf(f, "zh %s\n", zhHans_ ? "hans" : "trad");
  std::fprintf(f, "flags %u\n", LegacyFlagWord());
  std::fprintf(f, "equip");
  for (int i = 0; i < 7; ++i) {
    std::fprintf(f, " %d", equipIds_[i]);
  }
  std::fputc('\n', f);
  if (!inv_.empty()) {
    std::fprintf(f, "inv");
    for (const InvSlot& sl : inv_) {
      std::fprintf(f, " %d:%d", sl.itemId, sl.count);
    }
    std::fputc('\n', f);
  }
  if (!partyIds_.empty()) {
    std::fprintf(f, "party");
    for (int id : partyIds_) {
      std::fprintf(f, " %d", id);
    }
    std::fputc('\n', f);
  }
  std::fclose(f);

  // ---- v5（结构化，含 8192 位旗标）----
  SaveV5 sv{};
  InitSaveV5(&sv);
  sv.header.scene = static_cast<uint32_t>(mapId_);
  sv.header.x = static_cast<int32_t>(posX_);
  sv.header.y = static_cast<int32_t>(posY_);
  sv.header.money = 0;
  sv.header.facing = static_cast<uint8_t>(dir_);
  sv.header.zhHans = zhHans_ ? 1 : 0;
  sv.header.flagsVersion = 0;   // 0 = 我们自己的编号空间（3700+N），不是原版 0..8191
  std::snprintf(sv.header.playerName, sizeof(sv.header.playerName), "陳靖仇");
  std::memcpy(sv.flags, storyFlags_, sizeof(sv.flags));
  int pn = 0;
  for (int id : partyIds_) {
    if (pn >= static_cast<int>(kPartyCount)) {
      break;
    }
    sv.party[pn].charId = static_cast<uint16_t>(id);
    sv.party[pn].inParty = 1;
    ++pn;
  }
  const int stored = static_cast<int>(kPartyCount);
  sv.header.partyCount = static_cast<uint32_t>(pn < stored ? pn : stored);
  int invn = 0;
  for (const InvSlot& sl : inv_) {
    if (invn >= static_cast<int>(kInvCapacity)) {
      break;
    }
    sv.inventory[invn].itemId = static_cast<uint16_t>(sl.itemId);
    sv.inventory[invn].count = static_cast<uint16_t>(sl.count);
    ++invn;
  }
  sv.header.invCount = static_cast<uint32_t>(invn);
  // 符鬼 5 块原样带上（Init 里已经预读进 ghostRaw_）
  if (ghostRawValid_) {
    std::memcpy(sv.ghost, ghostRaw_, sizeof(sv.ghost));
  }
  const std::string v5Path = savePath_ + ".v5";
  if (!SaveV5Write(v5Path, sv)) {
    SDL_Log("save: v5 写失败 %s（%s）", v5Path.c_str(), SaveV5LastError());
  } else {
    SDL_Log("save: v5 已写 %s scene=%d x=%d y=%d party=%d inv=%d", v5Path.c_str(),
            mapId_, static_cast<int>(posX_), static_cast<int>(posY_), pn, invn);
  }
}

void MapScene::Destroy() {
  if (mapTexture_ != nullptr) {
    SDL_DestroyTexture(mapTexture_);
    mapTexture_ = nullptr;
  }
  for (int d = 0; d < MAPDIR_COUNT; ++d) {
    for (SDL_Texture* tex : sheets_[d].frames) {
      if (tex != nullptr) {
        SDL_DestroyTexture(tex);
      }
    }
    sheets_[d].frames.clear();
    sheets_[d].frameW = 0;
    sheets_[d].frameH = 0;
  }
  spellFx_.ForgetTextures();
  // 过场电影：先停解码线程（join），再释放纹理。
  // 不做的话 BinkPlayer 的析构会在 SDL_Quit 之后跑 SDL_DestroyTexture（野指针）。
  bik_.Stop();
  bik_.ForgetTexture();
  ready_ = false;
}

}  // namespace tzh
