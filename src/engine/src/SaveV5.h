// =============================================================================
// SaveV5.h —— 天之痕自研存档 v6（文件仍叫 SaveV5.*，结构体升到 SaveV6）
//
// 本文件是 **提案**（不直接进 engine/src）；施工见同目录 fix_savealign.patch + MERGE.md。
// 目标：把 v5 的结构向原版 `.sav` 对齐，补上会影响剧情连续性的缺失段。
//
// 对齐依据（逐条标注在字段注释里）：
//   【原版】tools/data/stats/route_probe/oss/OpenSWD3e/reverse/analysis/save-format.md（行号）
//   【我们】tools/data/stats/save_probe/sav_format.md（§ 小节）
//   【实测】引擎数据文件 / 本目录 test_savealign.cpp 跑出来的字节事实
//   【INFERRED】没有直接证据、按语义推的（报告里另外列清单）
//
// 相对 v5（42616 B）的结构变更（每一项都在本文件里有 static_assert 锁定）：
//   1. 头 128 → 160 B：新增 roleCount/musicCount/skillCapacity/fameBytes/dataFlags 等计数。
//   2. 队伍记录 64 → 64 B，但字段重排成「原版 60 B 布局 + 4 B 自研扩展」，
//      补 totalExperience/默契/反应/异常命中/闪躲/经验/攻防加成/unk2A/11 抗性/unk38。
//   3. 装备 4 槽（记录内）→ 16 槽（独立表，4×16×u16 = 128 B），原版「装备 0x40 字」。
//   4. 法术 magic[8]（记录内）→ 每角色变长表（计数 + 容量 64 的 id 数组），原版 4 张 0 结尾表。
//   5. 角色三段名 4×16 → 4×40（姓 10 / 名 10 / 小名 20，UTF-8 加宽）。
//   6. 背包 4 B/条 → 6 B/条（补 pending 语义）+ invCount 改成「已用条数」。
//   7. 补：maps.dat 角色表（2048×24 B）、队长/act/action/格子坐标、时钟、
//      场景音乐表（640×8 B）、返回点 0x40、战斗块 4×0x60、名声（原样块 2048 B）、
//      震动 0x84、两段提示文字 2×0x40。
//   8. `money` 降级为 `vars[0]` 的**只读镜像**（写档强制同步，读档以 vars[0] 为准）。
//
// 设计约束（沿用 v5）：
//   * POD、固定宽度、1 字节对齐、全部小端；可直接 fwrite/fread。
//   * 每个结构体 static_assert(sizeof/offsetof) —— 尺寸漂移编译期就炸。
//   * 未知的原版内容用 `unknownN/原样` 命名并在报告里写明，**不编字段**。
// =============================================================================
#ifndef XYJ_SAVE_V5_H_
#define XYJ_SAVE_V5_H_

#include <cstddef>
#include <cstdint>
#include <string>

namespace xyj {
namespace save {

// ---------------- 常量 ----------------
constexpr uint32_t kMagic = 0x364A5958u;         // 磁盘字节 'X','Y','J','6'
constexpr uint32_t kMagicLegacy = 0x354A5958u;   // v5 的 'X','Y','J','5'
constexpr uint16_t kVersion = 6;
constexpr uint16_t kVersionLegacy = 5;
constexpr uint32_t kHeaderSize = 160;

// 8192 位剧情旗标。flags_spec.md §1.1：原版 g_flags[1024]，id 0..8191。
// 交叉验证：原版 save-format.md L10「原长度 0x400」与我们 1024 B 一致（v5 早期 256 B 说已被否）。
constexpr uint32_t kFlagBytes = 1024;
constexpr uint32_t kFlagCount = kFlagBytes * 8u;  // 8192
constexpr uint32_t kVarCount = 64;                // flags_spec §2 dword[64]
constexpr uint32_t kPartyCount = 4;               // sav_format §5.1/§6.3
constexpr uint32_t kGhostCount = 5;               // sav_format §10 5×344 B
constexpr uint32_t kGhostBlockSize = 344;         // 16 SYSTEMTIME + 328 object
constexpr uint32_t kGhostObjectSize = 328;
constexpr uint32_t kThumbW = 160;
constexpr uint32_t kThumbH = 120;
constexpr uint32_t kThumbBytes = kThumbW * kThumbH * 2;  // 38400 RGB565
constexpr uint32_t kSceneNameBytes = 256;
constexpr uint32_t kCharNameBytes = 16;

// 原版结构宽度（【原版】save-format.md L11/L13/L16/L17/L19/L20）
constexpr uint32_t kRoleBytes = 0x18;        // maps.dat 表 1：12 word
constexpr uint32_t kMusicBytes = 8;          // maps.dat 表 2：4 word
constexpr uint32_t kEquipSlots = 16;         // 4×16 个字 = 原版「装备 0x40 字」
constexpr uint32_t kReturnPointBytes = 0x40;
constexpr uint32_t kBattleBlocks = 4;
constexpr uint32_t kBattleBlockBytes = 0x60;  // RoleBattleBlock：0x18 个 i32
constexpr uint32_t kBattleBytes = kBattleBlocks * kBattleBlockBytes;  // 0x180
constexpr uint32_t kShakeBytes = 0x84;       // 保持 u16 + 帧数 u16 + 偏移 0x80
constexpr uint32_t kPromptBytes = 0x40;      // 原版 0x34；UTF-8 加宽，见下

// 容量（我们的定长盘面需要上界；溢出策略见 MERGE.md §3）
// 角色表：engine/src/MapNpcs.gen.h 实测 1915 条（405 张图），留 2048 余量。
constexpr uint32_t kRoleCapacity = 2048;
// 场景音乐：engine/src/MapMusic.gen.h 实测 528 条，留 640 余量。
constexpr uint32_t kMusicCapacity = 640;
// 法术：SpellCatalog.gen.h 全局 124 条、4 人分摊；每角色 64 远超实测，仍留 warning 路径。
constexpr uint32_t kSkillCapacity = 64;
// 名声：原版是 LZO 容器（【它的实现】Fame::Save：0xA 头 + 数据），我们不解码、原样搬运。
// 2048 B 是容量而不是「已知内容」；我们的引擎还没有名声系统，写档 fameBytes=0。
constexpr uint32_t kFameCapacity = 2048;
constexpr uint32_t kInvCapacity = 128;  // 原版条数 UNKNOWN（sav_format §7/§12.6），沿用 v5 的 128

constexpr uint32_t kPayloadBytes =
    kFlagBytes +                            // 1024
    kRoleCapacity * kRoleBytes +            // 49152
    20 +                                    // mapState（队长/格子/act/action/方向）
    4 +                                     // clock
    kVarCount * 4u +                        // 256
    kPartyCount * 64u +                     // 256
    kPartyCount * kEquipSlots * 2u +        // 128
    kPartyCount * (2u + kSkillCapacity * 2u) +  // 520
    kInvCapacity * 6u +                     // 768
    kMusicCapacity * kMusicBytes +          // 5120
    kPartyCount * 40u +                     // 160（三段名）
    kReturnPointBytes +                     // 64
    kBattleBytes +                          // 384
    kFameCapacity +                         // 2048
    kShakeBytes +                           // 132
    kPromptBytes * 2u +                     // 128
    kGhostCount * kGhostBlockSize +         // 1720
    kSceneNameBytes +                       // 256
    kThumbBytes;                            // 38400
static_assert(kPayloadBytes == 100540, "payload size drift");

constexpr uint32_t kFileBytes = kHeaderSize + kPayloadBytes;  // 100700
static_assert(kFileBytes == 100700, "v6 file must be 100700 B");
// 与 v5（42616 B）的差值必须能逐项解释：
//   +32 头 | +128 装备 | +520 法术表 | +96 三段名 | +256 背包 | +2048 名声 |
//   +132 震动 | +64 返回点 | +384 战斗块 | +128 提示文字 | +5120 场景音乐 |
//   +49152 角色表 | +4 时钟 | +20 mapState   = +58084
static_assert(kFileBytes == 42616 + 58084, "size delta vs v5 must be explained");

#if defined(_MSC_VER)
#define XYJ_SAVE_PACKED
#pragma pack(push, 1)
#else
#define XYJ_SAVE_PACKED __attribute__((packed))
#endif

// ---------------- 头（160 B） ----------------
// 前 128 B 与 v5 逐字段同位（便于迁移），0x80 起是 v6 新增的计数/能力字段。
struct XYJ_SAVE_PACKED SaveHeaderV6 {
  uint32_t magic;        // +0x00 'X','Y','J','6'
  uint16_t version;      // +0x04 = 6
  uint16_t headerSize;   // +0x06 = 160
  uint32_t totalSize;    // +0x08 整个文件字节数（= 100700）
  uint32_t crc32;        // +0x0C 对全文件（本字段按 0 计）的 CRC32/IEEE
  uint32_t scene;        // +0x10 地图 id（【原版】7×dword 的第 2 个字）
  int32_t  x;            // +0x14 **像素**坐标（语义差 S4：原版是格子；见 MapStateV6.gridX）
  int32_t  y;            // +0x18 像素坐标
  uint32_t money;        // +0x1C 银两 —— **已降级为 vars[0] 的镜像**；写档强制同步，读档以 vars[0] 为准
  uint32_t playtimeSec;  // +0x20 游玩秒数（【原版】L15 dword，等价）
  uint32_t saveTimeUnix; // +0x24 存盘时刻（UTC 秒）；原版是 12 位 ASCII `YYYYMMDDHHMM`
  uint8_t  facing;       // +0x28 朝向（原版 7×dword 的第 7 个）
  uint8_t  zhHans;       // +0x29 1=简 0=繁
  uint8_t  flagsVersion; // +0x2A 0=自研旧编号 1=原版 0..8191
  uint8_t  reserved0;    // +0x2B 0
  uint32_t thumbBytes;   // +0x2C 0 或 38400
  uint16_t thumbW;       // +0x30 160
  uint16_t thumbH;       // +0x32 120
  uint32_t flagBytes;    // +0x34 1024
  uint32_t varCount;     // +0x38 64
  uint32_t partyCount;   // +0x3C 有效队伍记录数 0..4（v6 起是「已用」不是「容量」）
  uint32_t invCount;     // +0x40 有效背包条数 0..128（v6 起是「已用」不是「容量」）
  uint32_t ghostCount;   // +0x44 5
  char     playerName[kCharNameBytes];  // +0x48 UTF-8；原版此处实测是**地名**，地名请用 sceneName
  uint32_t reserved1[10]; // +0x58 .. +0x7F
  // ---- v6 新增 ----
  uint32_t roleCount;     // +0x80 maps.dat 角色表有效条数 0..2048（0 = 没有表，读档沿用 maps.dat）
  uint32_t roleCapacity;  // +0x84 = 2048
  uint32_t musicCount;    // +0x88 场景音乐表有效条数 0..640（0 = 沿用 maps.dat）
  uint32_t musicCapacity; // +0x8C = 640
  uint32_t skillCapacity; // +0x90 = 64
  uint32_t fameBytes;     // +0x94 名声原样块有效字节 0..2048（UNKNOWN，见报告）
  uint32_t dataFlags;     // +0x98 bit0=money 镜像有效 | bit1=角色表存在 | bit2=缩略图为自研 RGB565
  uint32_t reserved2;     // +0x9C 0
};
static_assert(sizeof(SaveHeaderV6) == 160, "header must be 160 B");
static_assert(offsetof(SaveHeaderV6, crc32) == 0x0C, "");
static_assert(offsetof(SaveHeaderV6, money) == 0x1C, "");
static_assert(offsetof(SaveHeaderV6, thumbBytes) == 0x2C, "");
static_assert(offsetof(SaveHeaderV6, playerName) == 0x48, "");
static_assert(offsetof(SaveHeaderV6, reserved1) == 0x58, "");
static_assert(offsetof(SaveHeaderV6, roleCount) == 0x80, "");
static_assert(offsetof(SaveHeaderV6, dataFlags) == 0x98, "");

constexpr uint32_t kDataFlagMoneyMirror = 1u << 0;
constexpr uint32_t kDataFlagRoleTable = 1u << 1;
constexpr uint32_t kDataFlagThumb565 = 1u << 2;

// ---------------- 队伍记录（64 B = 原版 60 B + 4 B） ----------------
// 字段名/宽度/顺序按【原版】party.h:22-57（0x3C = 60 B）逐偏移复刻，
// 这样导入/导出原版 60 B 记录时是**纯 memcpy + 4 B 自研尾巴**，不再有「语义对不上」的字段。
// 与原版不同的只有两处：
//   * +0x04 我们叫 totalExp（原版 totalExperience 是**總經驗**，不是升级用当前经验）；
//   * +0x20 exp 是升级用当前经验（【它的实现】标 inferred，我们沿用并标注 INFERRED）。
struct XYJ_SAVE_PACKED PartyV6 {
  int32_t  totalExp;      // +0x00 總經驗（原版 totalExperience）
  int16_t  hp;            // +0x04 生命
  int16_t  mp;            // +0x06 靈力
  int16_t  tp;            // +0x08 體力
  int16_t  maxHp;         // +0x0A
  int16_t  maxMp;         // +0x0C
  int16_t  maxTp;         // +0x0E
  int16_t  str;           // +0x10 力量
  int16_t  end;           // +0x12 耐力
  int16_t  intel;         // +0x14 智慧
  int16_t  spd;           // +0x16 敏捷（原版 inferred）
  int16_t  rapport;       // +0x18 默契
  int16_t  reaction;      // +0x1A 反應力
  int16_t  ailmentChance; // +0x1C 异常命中
  int16_t  evasion;       // +0x1E 閃躲
  int32_t  exp;           // +0x20 升级用当前经验（INFERRED：原版 level.dat dword）
  uint16_t status;        // +0x24 状态位，0x8000 = 战斗不能
  uint16_t attackBonus;   // +0x26 装备攻加成 —— **写档清零**（【原版】「+0x26 起 4 字节清零」）
  uint16_t defenseBonus;  // +0x28 装备防加成 —— **写档清零**
  uint16_t unk2A;         // +0x2A 未解（原版 unk2A，原样保留）
  uint8_t  level;         // +0x2C u8（原版也是 u8；v5 的 u16 收窄）
  uint8_t  resist[0x0B];  // +0x2D..+0x37 11 个元素抗性（原版 11 个；我们只懂前 5 = 金木水火土）
  uint8_t  unk38[4];      // +0x38..+0x3B 未解（原版 unk38[4]，原样保留）
  // ---- 以下 4 B 是自研扩展（原版没有 charId/inParty：它靠顺序 + 旗标 0x1E+n）----
  uint16_t charId;        // +0x3C 角色 id
  uint8_t  inParty;       // +0x3E 是否在队
  uint8_t  reserved0;     // +0x3F
};
static_assert(sizeof(PartyV6) == 64, "party record must be 64 B");
static_assert(offsetof(PartyV6, exp) == 0x20, "");
static_assert(offsetof(PartyV6, status) == 0x24, "");
static_assert(offsetof(PartyV6, attackBonus) == 0x26, "");
static_assert(offsetof(PartyV6, level) == 0x2C, "");
static_assert(offsetof(PartyV6, resist) == 0x2D, "");
static_assert(offsetof(PartyV6, unk38) == 0x38, "");
static_assert(offsetof(PartyV6, charId) == 0x3C, "");

// 原版 60 B 记录的字段数/偏移（供导入导出时断言用）
constexpr uint32_t kRoleRecordLegacyBytes = 0x3C;

// ---------------- 地图状态（20 B，原版 7×dword 的 28 B 去掉 scene 后的部分） ----------------
// 【原版】L12：队长、当前地图、控制角色 x、y、act、action、方向，共 7 个 dword。
// 当前地图仍在 header.scene；x/y 像素仍在 header.x/y（本引擎内部用像素）。
// 这里补的是 v5 完全没有的：队长、格子坐标、act、action。
struct XYJ_SAVE_PACKED MapStateV6 {
  uint32_t leaderId;   // +0x00 队长 id（原版第 1 个 dword）
  int32_t  gridX;      // +0x04 控制角色**格子** x（原版第 3 个 dword；header.x 是像素）
  int32_t  gridY;      // +0x08 格子 y
  int16_t  act;        // +0x0C 角色动作（原版 act）
  int16_t  action;     // +0x0E 动作帧
  int16_t  direction;  // +0x10 方向（与 header.facing 镜像；保留原版独立字段）
  uint16_t reserved0;  // +0x12
};
static_assert(sizeof(MapStateV6) == 20, "");
static_assert(offsetof(MapStateV6, act) == 0x0C, "");

// ---------------- 法术表（每角色）：计数 + 定长容量 ----------------
// 【原版】L13：4 张法术表，各以 0 结尾；item id 表示法术；读档时逐个插在表头后（**顺序反转**）。
// 我们是「计数 + 数组」，保存显示顺序。顺序语义的差异见 MERGE.md §5（导入/导出时反转）。
struct XYJ_SAVE_PACKED SkillListV6 {
  uint16_t count;                    // +0x00 有效条数 0..64
  uint16_t ids[kSkillCapacity];      // +0x02 法术 item id，0 = 空
};
static_assert(sizeof(SkillListV6) == 2 + 2 * kSkillCapacity, "");
static_assert(offsetof(SkillListV6, ids) == 2, "");

// ---------------- 角色三段名（40 B/人） ----------------
// 【原版】L14：RoleName × 4，每 0x20 = 姓 6 + 名 6 + 小名 0x14（Big5）。
// 我们是 UTF-8：6 B 只够 2 个汉字，故加宽到 姓 10 / 名 10 / 小名 20（总 40），语义不变。
struct XYJ_SAVE_PACKED RoleNameV6 {
  char surname[10];   // +0x00
  char given[10];     // +0x0A
  char nickname[20];  // +0x14
};
static_assert(sizeof(RoleNameV6) == 40, "");
static_assert(offsetof(RoleNameV6, given) == 10, "");
static_assert(offsetof(RoleNameV6, nickname) == 20, "");

// ---------------- 背包条目（6 B） ----------------
// 【原版】L13：`(编号, 数量)`，**待入数量以 `编号|0x8000` 另记**，0 结尾（变长）。
// 我们的定长版把待入数量拆成独立字段，避免 id 空间二义；导入/导出时按 |0x8000 合并/拆分。
struct XYJ_SAVE_PACKED InventoryEntryV6 {
  uint16_t itemId;   // +0x00 0 = 空
  uint16_t count;    // +0x02
  uint16_t pending;  // +0x04 待入数量（原版 `id|0x8000` 记录；0 = 无）
};
static_assert(sizeof(InventoryEntryV6) == 6, "");

// ---------------- maps.dat 角色表（24 B = 12 word） ----------------
// 【原版】L11：整张表随存档走，每条 0x18 B，第 12 字为角色变量（【它的实现】MapsRecord::RoleWord）。
// 字段顺序与 word 下标严格一致（w0..w11），导入/导出是纯 memcpy。
struct XYJ_SAVE_PACKED RoleEntryV6 {
  uint16_t map;        // w0 地图 id
  uint16_t role;       // w1 角色 id
  int16_t  act;        // w2 动作
  int16_t  action;     // w3 动作帧
  int16_t  direction;  // w4 方向
  int16_t  column;     // w5 格子列
  int16_t  row;        // w6 格子行
  int16_t  event;      // w7 事件脚本 id
  int16_t  path;       // w8 对话脚本 id（原版 RolePath）
  int16_t  step;       // w9 走位步数（原版 RoleStep）
  int16_t  flags;      // w10 角色标志
  int16_t  variables;  // w11 角色变量（talk 0xC5..0xCA 用）
};
static_assert(sizeof(RoleEntryV6) == kRoleBytes, "role entry must be 0x18 B");
static_assert(offsetof(RoleEntryV6, variables) == 22, "w11 must be the 12th word");

// ---------------- 场景音乐记录（8 B = 4 word） ----------------
// 【原版】L13：maps.dat 表 2 的场景音乐记录，每条 8 B，以 0 结尾；cue 0x800 未置时写回。
// 【它的实现】MusicBytes=8：w0 地图 id、w2 第一曲、w4 第二曲、w6 marks（MapMusic.gen.h 的 refA/refB/flags）。
struct XYJ_SAVE_PACKED MusicEntryV6 {
  uint16_t map;     // w0 地图 id（0 = 表尾）
  uint16_t first;   // w1 第一曲
  uint16_t second;  // w2 第二曲
  uint16_t marks;   // w3 marks（bit2 = 交还地图曲）
};
static_assert(sizeof(MusicEntryV6) == kMusicBytes, "");
static_assert(offsetof(MusicEntryV6, marks) == 6, "");

// ---------------- 返回点（0x40 = 64 B） ----------------
// 【原版】L16：+0 列、+2 行、+4 地图、+6 跟随 act、+8 计时帧、+0xC 计时事件；地图为 0 时用当前地图。
// +0x10 之后的 0x30 字节原版没有给语义 —— 我们保留为 unknown，不编字段。
struct XYJ_SAVE_PACKED ReturnPointV6 {
  int16_t  column;       // +0x00
  int16_t  row;          // +0x02
  uint16_t map;          // +0x04
  int16_t  followAct;    // +0x06 跟随 act
  uint32_t timerFrames;  // +0x08 计时帧
  uint32_t timerEvent;   // +0x0C 计时事件
  uint8_t  unknown0[0x30];  // +0x10 原版未给语义，原样保留（导入时抄、导出时回写）
};
static_assert(sizeof(ReturnPointV6) == kReturnPointBytes, "");
static_assert(offsetof(ReturnPointV6, timerFrames) == 0x08, "");
static_assert(offsetof(ReturnPointV6, unknown0) == 0x10, "");

// ---------------- 战斗块（每角色 0x60 = 0x18 个 i32） ----------------
// 【原版】L17：0x180 = 4×0x60（【它的实现】RoleBattleBlock::values[0x18]，0x004C6700）。
// 前 4 个下标在实现里有名字（怒/战斗数/所需战斗/下一特技），其余按战斗常量解释 —— 我们原样存 0x18 个 i32。
struct XYJ_SAVE_PACKED RoleBattleBlockV6 {
  int32_t values[0x18];  // +0x00..+0x5F；value[0] 怒 | [1] 战斗数 | [2] 所需战斗 | [3] 下一特技
};
static_assert(sizeof(RoleBattleBlockV6) == kBattleBlockBytes, "");

// ---------------- 震动（0x84 = 132 B） ----------------
// 【原版】L19：+0 保持、+2 帧数、+4 偏移 0x80 字节。
// 偏移的**元素类型**没证据（可能是 int8[128] 或 int16[64]）→ 用 raw bytes 保留，不猜。
struct XYJ_SAVE_PACKED ShakeV6 {
  uint16_t hold;        // +0x00 保持
  uint16_t frames;      // +0x02 帧数
  uint8_t  offset[0x80];  // +0x04 原版「偏移 0x80 字节」，元素语义 UNKNOWN
};
static_assert(sizeof(ShakeV6) == kShakeBytes, "");
static_assert(offsetof(ShakeV6, offset) == 4, "");

// ---------------- 符鬼对象（328 B，偏移与原版实测一致，v5 未变） ----------------
// 依据 sav_format.md §10.1（指南 + 实测；0x124==40 是决定性校验）。
// unknown0/1/2 原样保留，导入 swdghost.dat 后可整块回写。
// 注意：原版把符鬼写**独立文件** swdghost.dat（【原版】L22），我们仍内嵌（v5 设计选择，见 MERGE.md §6）。
struct XYJ_SAVE_PACKED GhostObjectV5 {
  char     name[16];        // +0x000 引擎自建档=UTF-8；ImportGhostBlockRaw 原样导入时仍是 Big5 字节
  uint32_t wit;             // +0x010 悟性 T6 <=100
  uint8_t  unknown0[0xEC];  // +0x014 未解区，原样保留
  uint32_t lingli;          // +0x100 靈力 T2 <=500
  uint32_t strength;        // +0x104 力量 T1 <=500
  uint32_t jingpo;          // +0x108 精魄 T3 <=100
  uint32_t wisdom;          // +0x10C 智慧 T4 <=100
  uint32_t agility;         // +0x110 敏捷 T5 <=100
  uint8_t  unknown1[0x10];  // +0x114 未解区
  uint32_t const40;         // +0x124 恒 40
  uint32_t spell[3];        // +0x128 奇术 id
  uint8_t  unknown2[0x14];  // +0x134 未解区
};
static_assert(sizeof(GhostObjectV5) == 328, "ghost object must be 328 B");
static_assert(offsetof(GhostObjectV5, wit) == 0x010, "");
static_assert(offsetof(GhostObjectV5, lingli) == 0x100, "");
static_assert(offsetof(GhostObjectV5, const40) == 0x124, "");
static_assert(offsetof(GhostObjectV5, spell) == 0x128, "");
static_assert(offsetof(GhostObjectV5, unknown2) == 0x134, "");

// SYSTEMTIME：8 个 uint16
struct XYJ_SAVE_PACKED GhostTimeV5 {
  uint16_t year, month, dayOfWeek, day, hour, minute, second, ms;
};
static_assert(sizeof(GhostTimeV5) == 16, "");

struct XYJ_SAVE_PACKED GhostBlockV5 {
  GhostTimeV5   time;    // +0x00   16
  GhostObjectV5 object;  // +0x10  328
};
static_assert(sizeof(GhostBlockV5) == 344, "ghost block must be 344 B");
static_assert(offsetof(GhostBlockV5, object) == 0x10, "");

// ---------------- 完整存档（内存镜像 = 磁盘镜像，100700 B） ----------------
struct XYJ_SAVE_PACKED SaveV6 {
  SaveHeaderV6      header;                       // +0x00000  160
  uint8_t           flags[kFlagBytes];            // +0x000A0  1024
  RoleEntryV6       roles[kRoleCapacity];         // +0x004A0  49152  maps.dat 表 1
  MapStateV6        mapState;                     // +0x0C4A0  20
  int32_t           clock;                        // +0x0C4B4  4      原版时钟（0..1000 回绕）
  int32_t           vars[kVarCount];              // +0x0C4B8  256    vars[0] = 金钱
  PartyV6           party[kPartyCount];           // +0x0C5B8  256
  uint16_t          equipment[kPartyCount][kEquipSlots];  // +0x0C6B8  128  原版「0x40 字」
  SkillListV6       skills[kPartyCount];          // +0x0C738  520   原版 4 张 0 结尾表
  InventoryEntryV6  inventory[kInvCapacity];      // +0x0C940  768
  MusicEntryV6      music[kMusicCapacity];        // +0x0CC40  5120  原版 maps.dat 表 2
  RoleNameV6        names[kPartyCount];           // +0x0E040  160   原版 RoleName ×4
  ReturnPointV6     returnPoint;                  // +0x0E0E0  64    原版 0x40
  RoleBattleBlockV6 battle[kBattleBlocks];        // +0x0E120  384   原版 0x180
  uint8_t           unknownFame[kFameCapacity];   // +0x0E2A0  2048  原版名声块：UNKNOWN，原样搬运
  ShakeV6           shake;                        // +0x0EAA0  132   原版 0x84
  char              promptTown[kPromptBytes];     // +0x0EB24  64    原版 0x34 地图提示（城镇）
  char              promptExit[kPromptBytes];     // +0x0EB64  64    原版 0x34 地图提示（出口）
  GhostBlockV5      ghost[kGhostCount];           // +0x0EBA4  1720
  char              sceneName[kSceneNameBytes];   // +0x0F25C  256   原版 0x20 Big5 地名
  uint8_t           thumbnail[kThumbBytes];       // +0x0F35C  38400
};
static_assert(sizeof(SaveV6) == kFileBytes, "v6 file must be 100700 B");
static_assert(offsetof(SaveV6, flags) == 0x00A0, "");
static_assert(offsetof(SaveV6, roles) == 0x04A0, "");
static_assert(offsetof(SaveV6, mapState) == 0xC4A0, "");
static_assert(offsetof(SaveV6, clock) == 0xC4B4, "");
static_assert(offsetof(SaveV6, vars) == 0xC4B8, "");
static_assert(offsetof(SaveV6, party) == 0xC5B8, "");
static_assert(offsetof(SaveV6, equipment) == 0xC6B8, "");
static_assert(offsetof(SaveV6, skills) == 0xC738, "");
static_assert(offsetof(SaveV6, inventory) == 0xC940, "");
static_assert(offsetof(SaveV6, music) == 0xCC40, "");
static_assert(offsetof(SaveV6, names) == 0xE040, "");
static_assert(offsetof(SaveV6, returnPoint) == 0xE0E0, "");
static_assert(offsetof(SaveV6, battle) == 0xE120, "");
static_assert(offsetof(SaveV6, unknownFame) == 0xE2A0, "");
static_assert(offsetof(SaveV6, shake) == 0xEAA0, "");
static_assert(offsetof(SaveV6, promptTown) == 0xEB24, "");
static_assert(offsetof(SaveV6, promptExit) == 0xEB64, "");
static_assert(offsetof(SaveV6, ghost) == 0xEBA4, "");
static_assert(offsetof(SaveV6, sceneName) == 0xF25C, "");
static_assert(offsetof(SaveV6, thumbnail) == 0xF35C, "");

// ---------------- v5 旧盘面（只用于迁移；字段/偏移与 v5 逐字节一致） ----------------
// 保留这份定义是为了：旧 v5 存档能被 SaveV6Read 自动识别并迁移，且 static_assert 锁死「我们没记错旧格式」。
namespace legacy {

struct XYJ_SAVE_PACKED PartyV5 {
  uint16_t charId;
  uint16_t level;
  uint32_t exp;
  uint16_t hp;
  uint16_t mp;
  uint16_t tp;
  uint16_t maxHp;
  uint16_t maxMp;
  uint16_t maxTp;
  uint16_t str;
  uint16_t end;
  uint16_t intel;
  uint16_t spd;
  uint8_t  resist[5];
  uint8_t  inParty;
  uint16_t status;
  uint16_t equip[4];
  uint16_t magic[8];
  uint16_t reserved0;
  uint16_t checksum;
};
static_assert(sizeof(PartyV5) == 64, "legacy party record must be 64 B");

struct XYJ_SAVE_PACKED InventoryEntryV5 {
  uint16_t itemId;
  uint16_t count;
};
static_assert(sizeof(InventoryEntryV5) == 4, "");

struct XYJ_SAVE_PACKED SaveHeaderV5 {
  uint32_t magic;
  uint16_t version;
  uint16_t headerSize;
  uint32_t totalSize;
  uint32_t crc32;
  uint32_t scene;
  int32_t  x;
  int32_t  y;
  uint32_t money;
  uint32_t playtimeSec;
  uint32_t saveTimeUnix;
  uint8_t  facing;
  uint8_t  zhHans;
  uint8_t  flagsVersion;
  uint8_t  reserved0;
  uint32_t thumbBytes;
  uint16_t thumbW;
  uint16_t thumbH;
  uint32_t flagBytes;
  uint32_t varCount;
  uint32_t partyCount;
  uint32_t invCount;
  uint32_t ghostCount;
  char     playerName[kCharNameBytes];
  uint32_t reserved1[10];
};
static_assert(sizeof(SaveHeaderV5) == 128, "legacy header must be 128 B");

struct XYJ_SAVE_PACKED SaveV5 {
  SaveHeaderV5      header;
  uint8_t           flags[kFlagBytes];
  int32_t           vars[kVarCount];
  PartyV5           party[kPartyCount];
  char              partyName[kPartyCount][kCharNameBytes];
  InventoryEntryV5  inventory[128];
  GhostBlockV5      ghost[kGhostCount];
  char              sceneName[kSceneNameBytes];
  uint8_t           thumbnail[kThumbBytes];
};
static_assert(sizeof(SaveV5) == 42616, "legacy v5 file must be 42616 B");
static_assert(offsetof(SaveV5, flags) == 0x0080, "");
static_assert(offsetof(SaveV5, vars) == 0x0480, "");
static_assert(offsetof(SaveV5, party) == 0x0580, "");
static_assert(offsetof(SaveV5, partyName) == 0x0680, "");
static_assert(offsetof(SaveV5, inventory) == 0x06C0, "");
static_assert(offsetof(SaveV5, ghost) == 0x08C0, "");
static_assert(offsetof(SaveV5, sceneName) == 0x0F78, "");
static_assert(offsetof(SaveV5, thumbnail) == 0x1078, "");
constexpr uint32_t kFileBytesV5 = 42616;

}  // namespace legacy

// ---------------- 旗标访问器（8192 位） ----------------
// flags_spec.md §1.2：原版 flags[id>>3] |= mask[id&7]，且没有边界检查。我们加上界，越界返回 false，
// **不做位掩码回绕**（3701 不得变成 1653）。
constexpr int kFlagIdMax = static_cast<int>(kFlagCount) - 1;  // 8191

inline bool FlagIdValid(int id) { return id >= 0 && id <= kFlagIdMax; }

inline bool FlagGet(const SaveV6& s, int id) {
  if (!FlagIdValid(id)) return false;
  return ((s.flags[id >> 3] >> (id & 7)) & 1u) != 0;
}

inline bool FlagSet(SaveV6* s, int id, bool on) {
  if (s == nullptr || !FlagIdValid(id)) return false;
  uint8_t& b = s->flags[id >> 3];
  const uint8_t m = static_cast<uint8_t>(1u << (id & 7));
  if (on) {
    b = static_cast<uint8_t>(b | m);
  } else {
    b = static_cast<uint8_t>(b & ~m);
  }
  return true;
}

// ---------------- 金钱：vars[0] 是唯一真源 ----------------
// 【原版】party.h:158 `Gold = 0`（变量 0 就是金钱），SavePreview 也把「解包数据 +4」当 gold。
// v5 把 money 放独立 header 字段，会与剧本变量 0 不同步。v6 起：
//   * Money()/SetMoney() 只碰 vars[0]；
//   * header.money 只是写档时的镜像（dataFlags bit0），读档以 vars[0] 为准。
// 注意：不能返回 int32_t&（GCC 拒绝把 packed 字段绑到非 const 引用），
// 要让玩家改钱请用 SetMoney(&s, v)。
inline int32_t Money(const SaveV6& s) { return s.vars[0]; }
inline void SetMoney(SaveV6* s, int32_t v) {
  if (s != nullptr) s->vars[0] = v;
}
// 把 header.money 同步成 vars[0]（写档前调用；写档函数自己也会调）。
// dataFlags bit2（缩略图 565）由写档函数按 thumbBytes 置/清，这里不动。
inline void SyncMoneyMirror(SaveV6* s) {
  if (s == nullptr) return;
  s->header.money = static_cast<uint32_t>(s->vars[0]);
  s->header.dataFlags |= kDataFlagMoneyMirror;
}

// ---------------- 符鬼属性上限（sav_format.md §10.1「指南」） ----------------
void ClampGhostStats(GhostObjectV5* g);

// 344 B 原版块 ↔ GhostBlockV5。原版块布局与本结构逐字节同构，故是 memcpy；
// 唯一目的是把 unknown0/1/2 原样保留下来（便于整块回写 swdghost.dat）。
bool ImportGhostBlockRaw(const uint8_t* raw344, GhostBlockV5* out);
bool ExportGhostBlockRaw(const GhostBlockV5& in, uint8_t* raw344);

// ---------------- CRC32（IEEE 802.3，反射，多项式 0xEDB88320） ----------------
// init 0xFFFFFFFF，逐字节，结果取反。测试向量 "123456789" → 0xCBF43926。
// 覆盖范围 = 整个文件，计算时把 +0x0C 的 crc32 字段本身按 0 计（v5 已收紧，v6 不变）。
uint32_t Crc32(const void* data, size_t n);

// ---------------- 读写 ----------------
// 失败原因放在 SaveV6LastError()；成功会清空。
const char* SaveV6LastError();
void SaveV6ClearError();

// 原子写：<path>.tmp → fsync → rename。会校正 header 的 magic/version/headerSize/totalSize/
// 容量字段/CRC，同步 money 镜像，清零 attackBonus/defenseBonus（原版行为），clamp 符鬼，
// 并把计数之外的定长容量区清零（读写确定性）。
// 计数越界（roleCount>2048 等）直接失败，不静默截断。
bool SaveV6Write(const std::string& path, const SaveV6& s);

// 校验并读取；v5 文件会**自动迁移**成 v6（warnings 非空时给出迁移告警）。
// 校验 magic/version/headerSize/容量字段/counts/totalSize/实际文件大小/CRC。
bool SaveV6ReadEx(const std::string& path, SaveV6* out, std::string* warnings);
inline bool SaveV6Read(const std::string& path, SaveV6* out) {
  return SaveV6ReadEx(path, out, nullptr);
}

// ---------------- 初始化 / 迁移 ----------------
// 清零并写入 v6 的固定头字段（magic/version/容量/thumbW/H/thumbBytes/partyCount）。
void InitSaveV6(SaveV6* s);

// v5 盘面 → v6。会做的事/丢的东西见 MERGE.md §4。
// warnings 非空时追加人类可读告警（money 冲突、装备槽映射、法术截断、NPC 表缺失…）。
bool MigrateSaveV5ToV6(const legacy::SaveV5& in, SaveV6* out, std::string* warnings);

// 把 v4 `save.txt` 文本迁移成 v6。cellW/cellH 用于把 v4 的格坐标换成像素。
bool MigrateSaveV4(const std::string& v4Text, float cellW, float cellH, SaveV6* out,
                   std::string* warnings);

// ---------------- v5 API 兼容别名 ----------------
// 现有调用点（engine/src/MapScene.cpp）只用 header/flags/party/inventory/ghost 这些仍在原名的字段，
// 因此 `SaveV5`/`SaveV5Read`/`SaveV5Write`/`InitSaveV5` 这些名字继续可用；装备/法术的字段访问变了（见 MERGE.md）。
using SaveV5 = SaveV6;
inline bool SaveV5Write(const std::string& path, const SaveV6& s) { return SaveV6Write(path, s); }
inline bool SaveV5Read(const std::string& path, SaveV6* out) { return SaveV6Read(path, out); }
inline void InitSaveV5(SaveV6* s) { InitSaveV6(s); }
inline const char* SaveV5LastError() { return SaveV6LastError(); }

}  // namespace save
}  // namespace xyj

#if defined(_MSC_VER)
#pragma pack(pop)
#endif

#endif  // XYJ_SAVE_V5_H_
