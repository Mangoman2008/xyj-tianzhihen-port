#pragma once

#include <SDL3/SDL.h>
#include "StoryVm.h"

#include <string>
#include <map>
#include <vector>

#include "BattleScenes.gen.h"
#include "EncounterTable.gen.h"
#include "ItemCatalog.gen.h"
#include "LevelTable.gen.h"
#include "SpellCatalog.gen.h"
#include "Treasure.gen.h"
#include "BattleSprites.gen.h"
#include "SpriteAlias.gen.h"
#include "Triggers.gen.h"   // D43：区域踩格 / D42：出口脚本（由 gen_triggers.py 生成）
#include "AniPlayer.h"
#include "BinkPlayer.h"   // 过场电影（.bik / Bink 1），接口与 AniPlayer 同形
#include "TswFile.h"
#include "MagicFxPlayer.h"

namespace tzh {

class FontAtlas;

// Direction order matches the game's walk actions 8..15: S, N, E, W, SE, NE, NW, SW.
enum MapDir {
  MAPDIR_S = 0,
  MAPDIR_N,
  MAPDIR_E,
  MAPDIR_W,
  MAPDIR_SE,
  MAPDIR_NE,
  MAPDIR_NW,
  MAPDIR_SW,
  MAPDIR_COUNT
};

// Walkable map scene: full-screen background map (all_map2.tsw) plus the
// protagonist walking sprite (all_char.tsw) with touch/keyboard control.
class MapScene {
 public:
  // renderer 被重建后：丢掉旧纹理、重载角色与当前地图（Surface 失效能自愈）
  void ReloadAfterRendererChange(SDL_Renderer* renderer, const std::string& gameDir);
  // 丢掉所有 GPU 纹理指针（对应的 renderer 即将销毁）
  void ForgetTextures();
  bool Init(SDL_Renderer* renderer, const std::string& gameDir);
  bool Ready() const { return ready_; }
  // Scene transition (the game's 0x000D GotoMap): fade out, load target map,
  // respawn at grid coords (16px/tile), fade in.
  void GotoMap(int mapId, float gridX, float gridY);
  void NextMap();  // 浏览模式：切到下一张地图
  void SetMusicLabel(const std::string& label) { musicLabel_ = label; }

  // -----------------------------------------------------------------------
  // 过场电影（.bik / Bink 1）：脚本 0xC2（实测 14 处）与开场脚本 100 的 op.BIK
  // 都走这里。非阻塞起播：播片期间 Update 推进、Draw 铺满；片尾（或被跳过）
  // 后由 Update 续跑被 0xC2 挡住的脚本 —— 脚本层面仍是"阻塞到片放完"，
  // 否则片后的 0x89/0x72 会在片头就触发（MERGE.md §2）。
  // name 来自脚本，大小写可能与磁盘不一致（9/13 处，如 op.BIK vs OP.bik），
  // 内部必须走 FindFileCi。返回 false = 文件/解码器打不开（脚本不阻塞）。
  // -----------------------------------------------------------------------
  bool PlayMovie(const std::string& name, bool allowSkip = true);
  bool MovieActive() const { return bik_.IsPlaying(); }
  int MapId() const { return mapId_; }

  // -------------------------------------------------------------------------
  // BGM（原版 3 通道：1 = 场景 / 2 = 剧情 / 3 = 战斗）
  // MapScene 只把脚本 0x72/0x89 翻译成「请求」；MusicPlayer 全部由 Engine 持有，
  // 进图换曲与战斗曲也在 Engine 里按 MapId / BattleActive() 触发。
  // -------------------------------------------------------------------------
  enum class BgmRequestKind {
    kNone,
    kRestoreScene,  // 0x89：撤掉剧情覆盖，回到当前地图的曲子
    kPlayTrack,     // 0x72 A>0：scene.Pause() + script.Play(name(A))
    kStopAll,       // 0x72 A==0：两路静音；地图曲留着，0x89 还能恢复
  };
  struct BgmRequest {
    BgmRequestKind kind = BgmRequestKind::kNone;
    int trackId = 0;  // 名表下标 1..109；kRestoreScene 时 = 当前地图的 trackId
  };
  // 取走队首请求；队列空返回 false（Engine 每帧 while 取空）。
  bool TakeBgmRequest(BgmRequest* out);
  bool Fading() const { return fadeState_ != 0; }
  // Engine 靠它判断战斗进出（战斗曲在 Engine 里触发，MapScene 不持有播放器）。
  bool BattleActive() const { return battlePhase_ != BT_NONE; }
  void HandleEvent(const SDL_Event& event);
  void Update(uint32_t dtMs);
  void Draw(SDL_Renderer* renderer, const FontAtlas& font);
  void Destroy();

 private:
  struct Sheet {
    std::vector<SDL_Texture*> frames;
    int frameW = 0;
    int frameH = 0;
    bool flip = false;
    uint32_t seq = 0;
    // 第 0 帧的不透明包围盒：贴图自带上下留白不一致，按 bbox 底部对齐才不会「浮起来」
    int bboxX = 0;
    int bboxY = 0;
    int bboxW = 0;
    int bboxH = 0;
  };

  struct MapLink {
    int from = 0;
    float gx0 = 0.0f;
    float gy0 = 0.0f;
    float gx1 = 0.0f;
    float gy1 = 0.0f;
    int to = 0;
    float tx = 0.0f;
    float ty = 0.0f;
  };

  bool LoadMapArchive(const std::string& gameDir);
  void LoadSaveState();
  void LoadGhostRaw();
  // ---- 标题（开始）界面 ----
  // 原版是 5 按钮主菜单（IDA: sub_428210 / DialogBox 0x6B），我们按用户要先做
  // 「開始遊戲 / 繼續 / 離開」三项；美术资源序号待 title_probe 定案后填。
  bool titleActive_ = true;
  // 全灭标记：原版打输是回标题（不读档、不补血），不是白送回地图
  bool battleLost_ = false;
  int titleSel_ = 0;
  bool hasSave_ = false;
  void TitleConfirm();
  // 触摸：标题/菜单（原版是鼠标点选，真机没有鼠标，必须有触摸分支）
  void TitleTap(float lx, float ly);
  void MenuTap(float lx, float ly);
  // 原版标题美术：exe 的 RT_BITMAP #113（背景 640x480）+ #114..#118（按钮 112x40）。
  // 引擎按 1.5x 等比放到 960x720 并水平居中（原版 4:3，我们是 16:9）。
  void LoadTitleArt();
  SDL_Texture* titleBg_ = nullptr;
  SDL_Texture* titleBtn_[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
  // 「啟承轉結」启动界面（原版真正的第一屏）
  SDL_Texture* qiBg_ = nullptr;
  SDL_Texture* qiGlow_[4] = {nullptr, nullptr, nullptr, nullptr};
  int titleHover_ = -1;
  // 剧情脚本 VM：talk1-4.dat 的 14-bit opcode 解释器（vm_probe 交付）
  ::StoryVm vm_;   // StoryVm 在全局命名空间（vm_probe 交付）
  bool vmReady_ = false;
  void RunNpcScript(int scriptId);
  // 0x58 BATTLE：脚本在等战斗时停在这里；BattleEnd() 之后从同一 pc 继续。
  bool storyPaused_ = false;
  int storyScript_ = 0;
  int storyPendingMap_ = -1;
  float storyPendingX_ = 0.0f;
  float storyPendingY_ = 0.0f;
  void PumpStory(int scriptId);
  int FlushStoryFlags();
  void ApplyStoryPendingMap();
  void ResumeStoryAfterBattle();
  // 0xC2：等片放完（或被跳过）后从同一 pc 继续（0xC4 会作为 2 字节空操作被跳过）
  void ResumeStoryAfterMovie();
  void SaveState() const;
  std::string savePath_;
  int saveTimerMs_ = 0;
  bool LoadMapById(int mapId, float gridX, float gridY);
  // 剧情 0x72/0x89 → BgmRequest（真正的播放由 Engine 做）
  void PlayScriptBgm(int trackId);
  void StopAllBgm();
  void RestoreSceneBgm();
  int IndexByMapId(int mapId) const;
  // 地图 → 背景记录下标（MapTheme.gen.h，按地图名和背景名配对得到的确定项），-1 表示未知
  int IndexByTheme(int mapId) const;
  // 该图的格子尺寸（MapGrid.gen.h）；查不到返回 false
  bool GridDims(int mapId, int* w, int* h) const;
  // 按新地图设定格子尺寸与每格像素（世界 = 背景像素 / 格子数）
  void SetGridForMap(int mapId);
  // 碰撞：从 huge.lmf 现解该图的属性网格，取出 tile & 0x40800000 的实心位
  bool LoadSolidGrid(int mapId);
  // 从 chunk 自带瓦片池拼背景、取属性网格（正路）
  bool LoadChunkMap(int mapId);

  bool CanStand(float mapX, float mapY) const;
  // 单格可走（格坐标）；越界 / 碰撞网格缺失 = false（fail-closed，对齐原版 FreeTile 的前提）。
  bool CanStandCell(int cx, int cy) const;
  // A* 寻路（原版 NewPath/FreeTile：8 方向、禁切角、目标格必须可走）。
  // 返回从起点到终点的格子序列（含起点），供 tap-to-move 逐格走。
  bool FindPathCells(int sx, int sy, int tx, int ty,
                     std::vector<std::pair<int, int>>* out) const;
  // 一步像素位移：目标格必须可走 + 单帧 >16px 切段 + 斜向禁切角。返回是否发生移动。
  bool StepMove(float dx, float dy);
  void LoadLinks(const std::string& gameDir);
  // D43：脚下格低 8 位 = rid；越界 / 没有 chunk → 0。
  int RegionRidAt(float mapX, float mapY) const;
  // 区域踩格判定（rid 锁存，键是 (mapId_, rid)）。返回 true = 该格由区域表接管，
  // CheckTriggers 不要再跑 MapLinks 的出口逻辑。
  bool CheckRegionTrigger();
  void CheckTriggers();
  void RefreshLinkInside();
  bool LoadCharacter(SDL_Renderer* renderer, const std::string& gameDir);
  Sheet LoadSheetBySeq(SDL_Renderer* renderer, const TswFile& tsw, uint32_t seq, bool flip);
  void FingerToLogical(const SDL_TouchFingerEvent& t, float* lx, float* ly);
  void WindowToLogical(float wx, float wy, float* lx, float* ly) const;
  void ComputeCamera(float* camX, float* camY) const;
  void SetWalkTargetFromLogical(float lx, float ly);
  int ComputeInputDir(bool* moving, float* speedScale) const;
  const Sheet& CurrentSheet() const;

  SDL_Renderer* renderer_ = nullptr;

  SDL_Texture* mapTexture_ = nullptr;
  int mapW_ = 0;
  int mapH_ = 0;
  std::string mapName_;
  std::string mapTswPath_;
  TswFile mapTsw_;
  int mapId_ = 0;
  int gridW_ = 0;      // 当前图的格子数（chunk W/H）
  int gridH_ = 0;
  float cellW_ = 8.0f;  // 1 格 = 多少屏幕像素（= 背景宽/gridW_）
  float cellH_ = 8.0f;
  // NPC 渲染
  struct NpcSprite {
    float x = 0.0f;
    float y = 0.0f;
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
    int role = 0;
    int script = 0;
    int srcX = 0;
    int srcY = 0;
  };
  TswFile charTsw_;                          // all_char.tsw 常驻（NPC 按需取帧）
  std::map<int, Sheet> npcSheets_;           // seq -> 站立帧
  // 战斗精灵：seq -> 多帧（Idle=槽位36 待机 / Attack=槽位40 攻击，见 BattleSprites.gen.h）
  std::map<int, Sheet> battleSheets_;
  int SeqByName(const std::string& name) const;
  const tzh::CompiledBattleSprite* SpriteMeta(int actor) const;
  const Sheet* BattleSheet(int seq);
  // 画一个战斗精灵；返回 false = 没有可用图（调用方退回色块）。
  // cx = 画面中心 x，groundY = 脚踩的地面线；outTop 回传绘制区上沿（给名字/血条定位）。
  bool DrawBattleSprite(SDL_Renderer* renderer, int actor, float cx, float groundY, bool attackPhase,
                        float maxH, float maxW, float* outTop);
  std::vector<NpcSprite> npcs_;
  // 对话：靠近的 NPC + 当前显示的对话行
  int talkRole_ = 0;
  int talkScript_ = 0;
  std::vector<std::string> talkLines_;
  int talkLine_ = 0;
  void LoadNpcs(int mapId);
  void DrawNpcs(SDL_Renderer* renderer, float camX, float camY, float playerY, bool beforePlayer);
  // 物件遮挡：脚在 placement.y1 之上的人物画在物件后面（chunk H+0x20 表）
  void DrawPlacementCovers(SDL_Renderer* renderer, float camX, float camY);
  // 中文：位图字模（Unicode 码点索引），从 files 目录的 npcfont_l8.bin 载入
  bool LoadChineseFont(const std::string& filesDir);
  void DrawChinese(SDL_Renderer* renderer, int x, int y, float scale, const std::string& text,
                   int maxWidth, int* outHeight);
  // 中英混排：中文走位图字模（24px 格），ASCII 走 8x8 位图字体。
  // 战斗日志/伤害数字必须是数字+中文混排，纯 DrawChinese 会把数字丢掉。
  void DrawMixedText(SDL_Renderer* renderer, const FontAtlas& font, int x, int y, float scale,
                     const std::string& text);
  int NpcTalkLines(int mapId, int role, std::vector<std::string>* out);
  bool TryTalkAtLogical(float lx, float ly);
  SDL_Texture* fontTex_ = nullptr;
  std::string hugePath_;              // huge.lmf 绝对路径
  std::vector<uint8_t> solidBits_;    // 每格 1 bit：1 = 实心
  int solidW_ = 0;
  int solidH_ = 0;
  // D43：与 solidBits_ 同一次解压顺手记下的每格 rid（chunk 属性网格的低 8 位）。
  // 最大 230*212 ≈ 48 KB（实测最大图），只在换图时分配一次。0 = 不在任何区域。
  std::vector<uint8_t> regionId_;
  // 最近一次锁存的 rid。判定键是 (mapId_, lastRid_)；不能用 scriptId ——
  // 同一张图里两个区域可能指向同一个脚本（map16 的 rid1 / rid6 都是 6001）。
  // 切图/脚本传送后由 LoadMapById 设成出生格的 rid，防止落地第一帧就再触发。
  int lastRid_ = 0;
  int blockedMs_ = 0;   // 寻路被挡住的累计时长
  int forceDirTimer_ = 0;  // 调试：强制朝向文件的轮询计时
  bool menuOpen_ = false;   // Enter 打开的主选单
  int menuTab_ = 0;
  // 第 6 页「天書」是系统页：false=五个按钮(存檔/讀取/記載/設定/離開)，
  // true=进入「記載」后的神魔異事錄列表。Esc/再按 Enter 返回。
  bool menuBook_ = false;
  int menuScroll_ = 0;      // 主菜单内容区滚动偏移
  std::string menuMsg_;     // 主菜单底部提示（穿装备的结果等）
  // 过场动画（.Ani）：格式见 AniPlayer.h
  AniPlayer ani_;
  // 过场电影（.bik）：BinkPlayer 内部起解码线程；脚本卡在 0xC2 等片。
  BinkPlayer bik_;
  bool moviePaused_ = false;     // 脚本正卡在 0xC2（vm_ 的 pc 已越过 C2、停在 C4 前）
  bool movieAllowSkip_ = true;   // false = 片头这类不允许跳过的片
  int movieScript_ = 0;          // 等片的脚本 id（片尾从这里续跑）
  std::string videoDir_;
  int aniTestIndex_ = 0;
  // 物品图标：all_item.tsw 里的 120x220 图鉴卡，运行时解码成缩略图
  TswFile itemTsw_;
  std::map<std::string, int> itemRecByName_;
  std::map<int, SDL_Texture*> itemIconTex_;
  // 图鉴（神魔異事錄）的怪物头像缓存：key = mon.dat recId，取 all_char.tsw 的 59 号槽（120x220 立绘）
  std::map<int, SDL_Texture*> monIconTex_;
  // all_char.tsw 条目名（"<actor>--<槽位>"）→ 记录序号；图鉴立绘走 "<recId>--59"
  std::map<std::string, int> charRecByName_;
  // 奇術页只放「能在 SpellCatalog 里查到」的 id：否则 MenuRowAt 返回 false，
  // 列表尾部会变成几行空白，光标走过去什么也不显示（用户说的"按不下去"就是它）。
  std::vector<int> spellRows_;
  SDL_Texture* ItemIcon(int itemCode);
  SDL_Texture* MonIcon(int recId);
  // PC 原版 UI 美术（all_sys.tsw）：九宫皮肤 + 任意帧
  TswFile sysTsw_;
  std::map<std::pair<int, int>, SDL_Texture*> sysFrameTex_;
  SDL_Texture* SysFrame(int seq, int frame);
  void DrawNinePatch(SDL_Renderer* renderer, int seq, const SDL_FRect& dst, float corner,
                     float scale);   // 图鉴立绘（all_char.tsw 槽 59）
  int menuMsgMs_ = 0;
  int MenuRowCount() const;
  // 取第 i 行的三段文本（左标签 / 右数值 / 副标题），没有则返回 false
  bool MenuRowAt(int i, std::string* col1, std::string* col2, std::string* col3) const;         // 当前页签 0..5 = 物品/裝備/奇術/煉妖/符鬼/天書
  // 中文文本模式：false = 繁体（原版，默认），true = 简体（OpenCC tw2s + 专名保护）
  bool zhHans_ = false;
  // 存档 v3 预留字段（等剧情 / 队伍系统落地后填真实值）
  // 剧情旗标：原版是 1024 字节位图（8192 个 flag），见 idadocs_probe/flags_spec.md。
  // v4 存档只存过 `flags %u`，所以低 32 位兼容旧档，其余位从 v5 存档来。
  uint8_t storyFlags_[1024] = {};
  // swdghost.dat 原始 1720 B（5×344），存档 v5 原样带上，保持整块可回写
  uint8_t ghostRaw_[1720] = {};
  bool ghostRawValid_ = false;
  std::string gameDir_;
  bool FlagGet(int id) const {
    return (id >= 0 && id < 8192) ? ((storyFlags_[id >> 3] >> (id & 7)) & 1) != 0 : false;
  }
  void FlagSet(int id, bool on) {
    if (id < 0 || id >= 8192) {
      return;   // 越界不写、不回绕
    }
    if (on) {
      storyFlags_[id >> 3] = static_cast<uint8_t>(storyFlags_[id >> 3] | (1u << (id & 7)));
    } else {
      storyFlags_[id >> 3] = static_cast<uint8_t>(storyFlags_[id >> 3] & ~(1u << (id & 7)));
    }
  }
  unsigned int LegacyFlagWord() const {
    unsigned int v = 0;
    for (int i = 0; i < 32; ++i) {
      if (FlagGet(i)) v |= (1u << i);
    }
    return v;
  }
  std::vector<int> partyIds_;
  // 对话选项分支（JSEL 0x57 的交互层）：等 W43 解出指令结构后由脚本驱动
  std::vector<std::string> talkChoices_;
  int talkChoiceSel_ = 0;
  void ShowChoices(const std::vector<std::string>& choices);
  void CloseChoices();
  int zhToastMs_ = 0;       // 切换繁简时右上角提示的剩余毫秒
  void LoadZhPref();
  void SaveZhPref();
  void ToggleZh();
  bool runMode_ = false;    // R：跑步 / 走路

  // Data-driven map links: from-map grid rect -> target map + spawn grid.
  std::vector<MapLink> links_;
  // Per-link "player currently inside" state: transitions fire on entering a
  // rect, so spawning inside one does not bounce straight back.
  std::vector<char> linkInside_;
  // 兼容兜底：矩形内没有任何可站格的 link（原版数据里有 15 条，出口格被画在实心墙上）。
  // 这 15 条在删掉「±2 放行区」后原本永远踩不到；CheckTriggers 对它们把触发圈外扩 1 格
  // （只扩触发，不放行实心格）。1 = solid-only。
  std::vector<char> linkSolidOnly_;
  bool LinkHasWalkableCell(const MapLink& l) const;

  // ---------------------------------------------------------------
  // 战斗（A 战斗核心）
  // ---------------------------------------------------------------
  enum BattlePhase {
    BT_NONE = 0,     // 不在战斗
    BT_INTRO,        // 进入演出（短暂）
    BT_COMMAND,      // 选命令
    BT_TARGET,       // 选目标
    BT_ITEM,         // 物品列表（战斗中）
    BT_SPELL,        // 奇术列表（战斗中）
    BT_SPELLFX,      // 法术演出（D03）：动画播完才结算，期间不接受输入
    BT_TREASURE,     // 法宝列表（战斗中）
    BT_ACTION,       // 结算/播放动作
    BT_RESULT,       // 显示结果/掉落
    BT_OVER,         // 战斗结束，等待退出
  };
  struct BattleEnemy {
    int id = 0;
    std::string name;
    int hp = 0;
    int maxHp = 0;
    int atk = 0;
    int def = 0;
    int spd = 0;
    bool alive = true;
    bool boss = false;
    float hx = 0.0f;   // 屏幕基准位置（脚底）
    float hy = 0.0f;
    // 状态异常（type 见 SpellCatalog.gen.h 的 StatusType，turns = 剩余回合）
    struct St { int type = 0; int turns = 0; };
    std::vector<St> status;
  };
  BattlePhase battlePhase_ = BT_NONE;
  std::vector<BattleEnemy> enemies_;
  int cmdSel_ = 0;          // 命令光标 0..4
  int targetSel_ = 0;       // 目标光标
  int enemySel_ = 0;        // 当前行动敌人（回合推进）
  int battleTimerMs_ = 0;   // 演出/结算计时
  int battleTurn_ = 0;      // 回合数
  // 玩家战斗数值（等 Dev 解出真实属性表后替换）
  // 玩家战斗数值：角色属性表还没解出来，先用「中期水平」占位
  int pHp_ = 420;
  int pMaxHp_ = 420;
  int pMp_ = 60;
  int pMaxMp_ = 60;
  int pSp_ = 0;      // 靈力（仙术消耗，level.dat 的 sp）
  int pMaxSp_ = 0;
  int pAtk_ = 110;
  int pDef_ = 45;
  int pSpd_ = 22;
  // 当前装备：MAPS.dat 区块 13 = 陳靖仇的初始装备（桃木劍/頭巾/棉布衣/藤鞋）
  // 装备槽：0武器 1頭 2身 3手 4足 5飾 6法寶
  int equipIds_[7] = {-1, -1, -1, -1, -1, -1, -1};
  static int SlotForItem(const tzh::CompiledItem& it);
  bool EquipItem(int itemId);   // 返回是否真的装上
  const tzh::CompiledItem* ItemByEffectId(int effectId) const;
  // 等级：按「敌人平均等级」取 level.dat 的表（真实数据），再叠装备
  int playerLevel_ = 1;
  void ApplyLevelStats();
  void PreparePlayerForBattle();
  // 原版物理伤害（ROLE::HitDamage @0x964bd 实测）：
  //   dmg = atk + 1 + rand(0, level/3+3)；再 dmg>def ? dmg-def : 1
  int PhysicalDamage(int atk, int def, int level);
  // 按真实公式反推敌人攻击缩放，使一回合总伤害 ≈ 玩家最大生命 1/3（BOSS 2/5）
  void RecalibrateEnemyPower(bool boss);
  // 装备加成叠到 pAtk_/pDef_/pSpd_/pElem_（不再重置基准）
  void ApplyEquipment();
  // 装备累计的五行抗性（金木水火土，来自物品表的 elem[]）
  int pElem_[5] = {0, 0, 0, 0, 0};
  // 本回合是否选了防御（敌人回合结束后清掉）：伤害减半
  bool defending_ = false;
  // 怪物表 atk 的折算系数，BattleStart 里按「一回合总伤害不超过玩家 HP 的 1/3」反推，
  // 防止一回合被秒。等真实角色属性表接上后删掉（见 BattleStart 里的注释）。
  float enemyAtkScale_ = 1.0f;
  // 背包：3 件真实药品（ItemCatalog.gen.h 里的 id），跨战斗保留
  struct InvSlot {
    int itemId = -1;
    int count = 0;
  };
  std::vector<InvSlot> inv_;
  int itemSel_ = 0;             // 物品列表光标
  // 玩家身上的状态异常
  std::vector<BattleEnemy::St> pStatus_;
  static const char* StatusName(int type);
  void ApplyStatus(std::vector<BattleEnemy::St>* list, int type, int turns);
  bool HasStatus(const std::vector<BattleEnemy::St>& list, int type);
  int TickStatus(std::vector<BattleEnemy::St>* list);   // 回传中毒类扣血总量
  void ClearStatusByKind(std::vector<BattleEnemy::St>* list, bool onlyBad);
  // 法宝状态（对应 Treasure.gen.h 的 7 类效果）
  int treasureSel_ = 0;
  int invincibleTurns_ = 0;   // 玉佛印
  int aoeNext_ = 0;           // 武神魂玉：下一次普攻打全体
  int comboNext_ = 0;         // 電光聖鐲/姜公膽：下一次普攻两段
  int chargeMul_ = 1;         // 奇魄古玉：下一次普攻倍率
  int counterPct_ = 0;        // 歸靈指套：反伤百分比
  void ApplyPlayerHit(BattleEnemy& e, int dmg, bool crit);
  void OpenTreasureMenu();
  bool UseTreasure(int idx);
  void DrawTreasureMenu(SDL_Renderer* renderer, const FontAtlas& font);
  // 已习得的仙术（level.dat 里 level <= playerLevel_ 的 skillId，去重）
  std::vector<int> learnedSpells_;   // 战斗内：当前等级已学
  std::vector<int> allSpells_;       // 主菜单：全表（按习得等级排序），不依赖存档进度
  int spellSel_ = 0;
  void OpenSpellMenu();
  bool CastSpell(int spellId);
  void DrawSpellMenu(SDL_Renderer* renderer, const FontAtlas& font);
  void InitInventory();
  void OpenItemMenu();
  bool UseItem(int slotIndex);   // 返回是否真的消耗了一件（失败时给出提示）
  void DrawItemMenu(SDL_Renderer* renderer, const FontAtlas& font);
  // 伤害飘字：击中敌人/玩家时数字上浮淡出
  struct FloatNum {
    float x = 0.0f;
    float y = 0.0f;
    int val = 0;
    int lifeMs = 0;
    bool crit = false;
    bool onEnemy = true;
  };
  std::vector<FloatNum> floatNums_;
  void BattleAddFloat(float x, float y, int val, bool crit, bool onEnemy);
  std::string battleMsg_;   // 战斗日志行
  std::vector<std::string> battleLog_;  // 最近几条
  bool battleEscaped_ = false;
  bool battleWon_ = false;
  // D03 法术演出：CastSpell 扣资源后进 BT_SPELLFX；ResolveSpell 承接原结算逻辑。
  MagicFxPlayer spellFx_;
  int pendingSpell_ = -1;
  int pendingSpellTarget_ = 0;
  float pendingSpellX_ = 0.0f;
  float pendingSpellY_ = 0.0f;
  bool PlaySpellFx(int spellId);
  bool ResolveSpell(int spellId, int targetSel);
  void RefundSpellCost(int spellId);
  void BattleStart(const std::vector<int>& enemyIds, bool boss);
  // 按 battle.ffd 的场景 id 开战（真实敌组 + 站位 + 背景）
  void BattleStartScene(int sceneId);
  // 战斗背景：battle.ffd 的 bgId → all_map2.tsw 的 seq，640x400
  SDL_Texture* battleBgTex_ = nullptr;
  int battleBgId_ = 0;
  SDL_Texture* BattleBackground(int bgId);
  void BattleEnd();
  void BattleCommand(int sel);
  void BattleEnemyTurn();
  void BattleDraw(SDL_Renderer* renderer, const FontAtlas& font);
  void BattleHandleKey(SDL_Keycode key);
  void BattlePushMsg(const std::string& s);

  std::string musicLabel_;
  // 脚本 BGM 请求队列（按脚本顺序排队，Engine 每帧取空）
  std::vector<BgmRequest> bgmRequests_;
  int gateMs_ = 0;  // >0 时在画面上提示「此路暂时不通」
  int fadeState_ = 0;  // 0 idle, 1 fading out, 2 fading in
  float fade_ = 0.0f;
  int pendingMapId_ = 0;
  float pendingGx_ = 0.0f;
  float pendingGy_ = 0.0f;

  Sheet sheets_[MAPDIR_COUNT];

  float posX_ = 320.0f;  // feet position in map pixels
  float posY_ = 300.0f;
  int dir_ = MAPDIR_S;
  bool moving_ = false;
  uint32_t animMs_ = 0;
  size_t animFrame_ = 0;

  // D15 踩地雷：按「跨过的格子数」计步（原版 gBtlStepCount 语义），不是按像素。
  int encounterGridX_ = -1;   // 上一帧所在格；-1 = 刚载入地图，先对齐不算一步
  int encounterGridY_ = -1;
  int encounterCooldown_ = 0;  // 战斗后保护步数
  int encounterSteps_ = 0;     // 累计步数（日志/调试）
  int encounterBattles_ = 0;   // 本局走路触发的战斗数
  bool MaybeEncounter();

  bool keyUp_ = false;
  bool keyDown_ = false;
  bool keyLeft_ = false;
  bool keyRight_ = false;

  bool touchActive_ = false;
  SDL_FingerID touchId_ = 0;
  float touchAnchorX_ = 0.0f;
  float touchAnchorY_ = 0.0f;
  float touchVecX_ = 0.0f;
  float touchVecY_ = 0.0f;

  // Pointer/mouse drag steering (2in1 & pointer devices deliver mouse events).
  bool mouseActive_ = false;
  float mouseAnchorX_ = 0.0f;
  float mouseAnchorY_ = 0.0f;
  float mouseVecX_ = 0.0f;
  float mouseVecY_ = 0.0f;

  // Tap-to-move target (map pixels); released taps set it, walking clears it.
  bool walkToActive_ = false;
  std::vector<std::pair<int, int>> pathCells_;   // A* 结果（格子坐标）
  size_t pathIdx_ = 0;
  float walkTargetX_ = 0.0f;
  float walkTargetY_ = 0.0f;

  uint32_t logTimerMs_ = 0;
  bool ready_ = false;
};

}  // namespace tzh
