// GENERATED-ish: 方案来自 tools/data/stats/party_probe/（属主 party_probe/verify_party.py）
// 只搬运不改数值。等级表从「加入等级」开始：靖仇 L1 / 小雪 L4 / 玉兒 L13 / 張烈 L8。
// Party.gen.h.proposal —— 《天之痕》四人队伍数据模型（提案，**不要**放进 engine/src）
//
// 目标：把「引擎里只有一个陳靖仇」变成「我方 1..4 人」所需的最小数据结构。
// 本文件不编译、不 include 进引擎，只作为落地时的抄写源（copy-paste source）。
//
// ─────────────────────────────────────────────────────────────────────────────
// 数据来源（全部实测，行号 = 2026-12-06 的 engine/src 版本）
// ─────────────────────────────────────────────────────────────────────────────
//   L1   engine/src/LevelTable.gen.h   每级「总量」表（不是增量！），来自 level.dat 0x848
//   M1   engine/src/MonStats.gen.h:23..26  kCompiledMons[0..3] = 4 位主角（recId 全 0）
//   I1   engine/src/ItemCatalog.gen.h:23   who 掩码注释：0x10 张烈/0x20 玉儿/0x40 小雪/0x80 靖仇
//   S1   tools/data/stats/save_probe/Saver.gen.h.proposal:86..111  PartyV5（64 B × 5 槽）
//   C1   engine/src/MapScene.cpp:2517..2529  ApplyLevelStats（现有单角色公式）
//
// 关键结论（详见 REPORT.md）：
//   · level.dat 每个角色的表**只从「加入等级」开始**：靖仇 1 / 小雪 4 / 玉儿 13 / 张烈 8。
//     所以「L1 属性」只有靖仇有；另外三人最低只有加入级那一行。这不是缺数据，是原表形状。
//   · MonStats 里 4 位主角的 words[11]（怪物口径的 hp）全是 0 → MonStats **不能**当属性来源，
//     只能取「名字」与「recId/MonStats 数组下标」（立绘、战斗精灵用）。
//   · MonStats 的主角顺序是 陳靖仇/于如雪/張烈/拓拔玉兒，与 LevelTable 的
//     陳靖仇/于小雪/拓拔玉儿/张烈 **不同**（張烈 与 拓拔玉兒 互换）→ 两套 id 绝不能混用。
//
// 本文件用 **LevelTable 的 CharacterIndex 当唯一 id 空间**（0..3），
// MonStats 的顺序另存为 monIndex 字段，只给立绘/精灵查表用。
//
// ─────────────────────────────────────────────────────────────────────────────

#pragma once

#include "LevelTable.gen.h"   // LevelStat / LevelRange / kLevelRanges / kCharCount

namespace tzh {

// CharacterIndex 在 LevelTable.gen.h:27..33 已经定义（kCharChenJingchou..kCharCount），
// 这里只做别名，避免两套枚举打架。
enum PartyMemberId : int {
    kPartyChenJingchou = kCharChenJingchou,  // 0
    kPartyYuXiaoxue    = kCharYuXiaoxue,     // 1
    kPartyTuobaYuer    = kCharTuobaYuer,     // 2
    kPartyZhangLie     = kCharZhangLie,      // 3
    kPartyMemberCount  = kCharCount          // 4
};

// 与 Saver.gen.h.proposal 的 kPartyCount=5 / 64 B 槽位对齐：5 个存档槽，最多 4 人上场。
constexpr int kPartySaveSlots   = 5;
constexpr int kPartyActiveMax   = 4;
constexpr int kPartyMaxLevel    = 60;   // level.dat 表到 60 为止（61..218 级记录属于别的表）
constexpr int kPartyEquipSlots  = 7;    // 武器/頭/身/手/足/飾/法寶（MapScene.cpp:2385 的 7 格）

// ─────────────────────────────────────────────────────────────────────────────
// 1) 基础值表
// ─────────────────────────────────────────────────────────────────────────────
// base* 的语义：**该角色可用的最低等级那一行**（level.dat 原值，绝对总量）。
//   · 靖仇 startLevel=1，所以 base 就是 L1；
//   · 小雪/玉儿/张烈 startLevel>1，base 是「加入时属性」，不是 L1（L1 在原表里不存在）。
// 需要「某个具体等级」的属性时不要拿 base 做线性成长，一律走下面的 PartyDerive()
// ——level.dat 是总量表，任何 base+growth 的写法都会和原版对不上。
//
// 字段顺序按需求单原样保留，后面追加的是本提案需要的补充字段。
struct PartyMemberStat {
    int         id;        // LevelTable CharacterIndex（0..3），也是存档/脚本里建议使用的 id
    const char* name;      // 繁體（level.dat / LevelTable 的写法）
    int baseHp, baseMp, baseStr, baseDur, baseInt, baseSpd;  // 见上方 base* 语义
    int whoMask;           // ItemCatalog.gen.h:23 的 who 位（**反序**：靖仇 0x80、张烈 0x10）
    // ↓ 补充字段
    int         joinLevel;   // = level.dat 该角色表的第一行等级（61 - 行数，level_probe/findings.md:11）
    int         monIndex;    // MonStats.gen.h kCompiledMons 的下标（立绘/精灵用，不是 id！）
    const char* nameHans;    // 简体显示名（引擎 zhHans_ 切换用）
    const char* monAlias;    // MonStats 里的写法（对不上时以那边为准做显示）
};

static const PartyMemberStat kPartyMembers[kPartyMemberCount] = {
    // id 0 陳靖仇
    //   base: LevelTable.gen.h:37  {1, 100,35,20, 8,6,10,24, 0, 0}      （L1，表从 L1 起）
    //   who : ItemCatalog.gen.h:23 注释 0x80 = 靖仇；首件专属装备 id=1 桃木劍 who=128
    //   mon : MonStats.gen.h:23  kCompiledMons[0] "陳靖仇" recId=0 kind=0
    //   range: LevelTable.gen.h:281 { "陈靖仇", kChenJingchou, 60, 1 }
    {0, "陳靖仇", 100, 35, 8, 6, 10, 24, 0x80, /*join*/ 1, /*mon*/ 0, "陈靖仇", "陳靖仇"},

    // id 1 于小雪
    //   base: LevelTable.gen.h:102 {4, 344,203,42, 11,10,19,27, 372, 0}   （L4 = 加入级）
    //   who : 0x40 = 小雪；首件专属装备 who=64（青銅奇環，ItemCatalog 内 who=0x40 共 15 件）
    //   mon : MonStats.gen.h:24  kCompiledMons[1] "于如雪" recId=0 kind=0   ← 名字写成「如雪」
    //   range: LevelTable.gen.h:282 { "于小雪", kYuXiaoxue, 57, 4 }
    {1, "于小雪", 344, 203, 11, 10, 19, 27, 0x40, /*join*/ 4, /*mon*/ 1, "于小雪", "于如雪"},

    // id 2 拓拔玉兒
    //   base: LevelTable.gen.h:164 {13, 1205,305,339, 44,35,43,31, 3730, 0} （L13 = 加入级）
    //   who : 0x20 = 玉儿；首件专属装备 who=32（月苗刀，who=0x20 共 15 件）
    //   mon : MonStats.gen.h:26  kCompiledMons[3] "拓拔玉兒" recId=0 kind=0   ← 下标是 3！
    //   range: LevelTable.gen.h:283 { "拓拔玉儿", kTuobaYuer, 48, 13 }
    {2, "拓拔玉兒", 1205, 305, 44, 35, 43, 31, 0x20, /*join*/ 13, /*mon*/ 3, "拓跋玉儿",
     "拓拔玉兒"},

    // id 3 張烈
    //   base: LevelTable.gen.h:217 {8, 836,173,342, 30,35,14,27, 2394, 0}   （L8 = 加入级）
    //   who : 0x10 = 张烈；首件专属装备 who=16（赤鐵棒，who=0x10 共 11 件）
    //   mon : MonStats.gen.h:25  kCompiledMons[2] "張烈" recId=0 kind=0      ← 下标是 2！
    //   range: LevelTable.gen.h:284 { "张烈", kZhangLie, 53, 8 }
    {3, "張烈", 836, 173, 30, 35, 14, 27, 0x10, /*join*/ 8, /*mon*/ 2, "张烈", "張烈"},
};
static_assert(sizeof(kPartyMembers) / sizeof(kPartyMembers[0]) == kPartyMemberCount,
              "kPartyMembers 必须正好 4 条");

// 装备/道具判定用的掩码。**不要**用 (1 << id)：反序的。
inline int PartyWhoMask(int memberId) {
    if (memberId < 0 || memberId >= kPartyMemberCount) return 0;
    return kPartyMembers[memberId].whoMask;
}

// 该角色能不能用这件装备/道具（who==0 或 0xF0 = 全体）
inline bool PartyCanUse(int memberId, int who) {
    if (who == 0 || who == 0xF0) return true;
    const int mask = PartyWhoMask(memberId);
    return mask != 0 && (who & mask) != 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// 2) 等级 → 属性（**必须**与 MapScene::ApplyLevelStats 同构）
// ─────────────────────────────────────────────────────────────────────────────
// 现有实现（MapScene.cpp:2517..2529）：
//   findLevelStat(kCharChenJingchou, playerLevel_)
//   pMaxHp_ = st->hp; pMaxMp_ = st->mp; pMaxSp_ = st->sp;
//   pAtk_   = st->str;              // 力量当攻击（占位映射，真公式未解）
//   pDef_   = st->endurance;        // 耐力当防御
//   pSpd_   = st->agi;
//   （st == nullptr 时直接 return，保留旧值 —— 这是 bug，见下面的差异说明）
//
// 本提案只把「角色」变成参数 + 修掉 nullptr 分支，映射逐字保持一致。
struct PartyStatBlock {
    int  maxHp = 0;
    int  maxMp = 0;
    int  maxSp = 0;
    int  atk   = 0;   // = LevelStat::str
    int  def   = 0;   // = LevelStat::endurance
    int  spd   = 0;   // = LevelStat::agi
    int  intel = 0;   // = LevelStat::wisdom，目前战斗/奇术都没用到（见 UNKNOWN）
    int  exp   = 0;   // = LevelStat::exp，本级累计阈值
    bool exact = false;  // false = 请求等级低于加入级，返回值被抬到加入级（非原版数值）
    bool valid = false;  // false = memberId 越界
};

inline PartyStatBlock PartyDerive(int memberId, int level) {
    PartyStatBlock b;
    if (memberId < 0 || memberId >= kPartyMemberCount) {
        return b;   // valid=false
    }
    const LevelRange& r = kLevelRanges[memberId];
    int lv = level;
    b.exact = true;
    if (lv < r.startLevel) {   // 加入前没有表行：抬到加入级并标记
        lv = r.startLevel;
        b.exact = false;
    }
    if (lv > kPartyMaxLevel) {
        lv = kPartyMaxLevel;   // 超过 60 一律取 60（PreparePlayerForBattle 也 clamp 到 60）
    }
    const LevelStat& st = r.data[lv - r.startLevel];
    b.maxHp = st.hp;
    b.maxMp = st.mp;
    b.maxSp = st.sp;
    b.atk   = st.str;
    b.def   = st.endurance;
    b.spd   = st.agi;
    b.intel = st.wisdom;
    b.exp   = st.exp;
    b.valid = true;
    return b;
}

// 与旧实现的三处**已知差异**（落地时必须二选一，不能装作一样）：
//   D1  旧代码 st==nullptr → return，属性保持上一次战斗的值（小雪 L1..L3 会拿到靖仇的数据）。
//       本提案 → 抬到 joinLevel 并置 exact=false，由调用方决定是否拦「还没加入」。
//   D2  旧代码只 clamp 到 [1,60]（MapScene.cpp:2652），本提案 clamp 到 [joinLevel,60]。
//   D3  旧代码没有 intel；本提案存了 st->wisdom，但目前**没有任何消费方**（见 REPORT 的 UNKNOWN）。

// ─────────────────────────────────────────────────────────────────────────────
// 3) 队伍槽位（内存态；写档时映射到 PartyV5）
// ─────────────────────────────────────────────────────────────────────────────
struct PartySlot {
    int  memberId = -1;   // -1 = 空槽；否则 0..3
    int  level    = 1;    // 1..60
    int  exp      = 0;    // 本级累计阈值（LevelStat::exp）
    int  hp = 0, mp = 0, sp = 0;   // 当前值（战斗内会被改）
    int  maxHp = 0, maxMp = 0, maxSp = 0;
    int  atk = 0, def = 0, spd = 0;   // 等级表基准；装备由调用方用 ApplyEquipment 同款逻辑叠加
    int  equipIds[kPartyEquipSlots] = {-1, -1, -1, -1, -1, -1, -1};
    int  elem[5] = {0, 0, 0, 0, 0};   // 五行抗性（ApplyEquipment 累加）
    unsigned statusBits = 0;          // 对齐 PartyV5::status（u16），位定义待定
    bool inParty = false;             // ← 对应 PartyV5::inParty（+0x21）
    bool defending = false;           // 原 defending_，改成 per-member
    bool alive() const { return hp > 0; }
    bool usable() const { return memberId >= 0 && inParty && alive(); }
};

// 队伍：4 个成员槽 + 上场顺序。原版是 12 槽（4 上场 + 8 候补，角色系统.md §6.1），
// 本作只有 4 个可玩角色，所以 4 槽就够；PartyV5 留 5 条记录（1 条空位）与之兼容。
struct PartyRoster {
    PartySlot slots[kPartyMemberCount];
    int  active[kPartyActiveMax] = {0, -1, -1, -1};  // memberId 的出手/站位顺序
    int  activeCount = 0;
    int  leaderId = 0;   // 地图上显示/存档 playerName 的那个

    // 按等级表刷新某人上限（不改当前 hp/mp/sp）
    void Recompute(int idx) {
        PartySlot& s = slots[idx];
        const PartyStatBlock b = PartyDerive(s.memberId, s.level);
        if (!b.valid) return;
        s.maxHp = b.maxHp; s.maxMp = b.maxMp; s.maxSp = b.maxSp;
        s.atk = b.atk; s.def = b.def; s.spd = b.spd;
        s.exp = b.exp;
        if (s.hp > s.maxHp) s.hp = s.maxHp;
        if (s.mp > s.maxMp) s.mp = s.maxMp;
        if (s.sp > s.maxSp) s.sp = s.maxSp;
    }

    // 加入：找空槽，等级低于加入级时抬到加入级，HP/MP/SP 补满
    int Join(int memberId) {
        if (memberId < 0 || memberId >= kPartyMemberCount) return -1;
        for (int i = 0; i < kPartyMemberCount; ++i) {
            if (slots[i].memberId == memberId) {     // 已在队：只置位，不重置等级
                slots[i].inParty = true;
                return i;
            }
        }
        for (int i = 0; i < kPartyMemberCount; ++i) {
            if (slots[i].memberId < 0) {
                PartySlot& s = slots[i];
                s = PartySlot{};
                s.memberId = memberId;
                s.level = kPartyMembers[memberId].joinLevel;
                if (s.level < 1) s.level = 1;
                s.inParty = true;
                Recompute(i);
                s.hp = s.maxHp; s.mp = s.maxMp; s.sp = s.maxSp;
                if (activeCount < kPartyActiveMax) active[activeCount++] = i;
                return i;
            }
        }
        return -1;   // 满了
    }

    // 离队：清 inParty + 从 active 里摘掉（存档里保留记录，原版也是留 60 B 空记录）
    void Leave(int memberId) {
        for (int i = 0; i < kPartyMemberCount; ++i) {
            if (slots[i].memberId != memberId) continue;
            slots[i].inParty = false;
            slots[i].hp = 0;
            for (int k = 0; k < activeCount; ++k) {
                if (active[k] != i) continue;
                for (int m = k; m + 1 < activeCount; ++m) active[m] = active[m + 1];
                active[--activeCount] = -1;
                break;
            }
        }
    }

    // 队伍全灭判定（替代现在的 pHp_ <= 0 单人判断）
    bool AllDown() const {
        for (int k = 0; k < activeCount; ++k) {
            const PartySlot& s = slots[active[k]];
            if (s.inParty && s.hp > 0) return false;
        }
        return true;
    }

    // 出手顺序：按 spd 降序（同速时按 active 下标，保持稳定）。ATB 见 party_in_battle.md §3。
    void BuildTurnOrder(int* outSlots, int* outCount) const {
        int n = 0;
        for (int k = 0; k < activeCount; ++k) {
            const PartySlot& s = slots[active[k]];
            if (s.inParty && s.hp > 0) outSlots[n++] = active[k];
        }
        for (int i = 1; i < n; ++i) {           // 插入排序：n<=4，够用
            const int key = outSlots[i];
            const int keySpd = slots[key].spd;
            int j = i - 1;
            while (j >= 0 && slots[outSlots[j]].spd < keySpd) {
                outSlots[j + 1] = outSlots[j];
                --j;
            }
            outSlots[j + 1] = key;
        }
        *outCount = n;
    }
};

// 开局状态：只有靖仇，L1（对齐 MapScene.cpp:2652 的 playerLevel_ 与 PreparePlayerForBattle）
inline PartyRoster PartyNewGameRoster() {
    PartyRoster r;
    for (int i = 0; i < kPartyMemberCount; ++i) {
        r.slots[i] = PartySlot{};
        r.slots[i].memberId = -1;
    }
    r.activeCount = 0;
    r.leaderId = kPartyChenJingchou;
    r.Join(kPartyChenJingchou);
    r.slots[0].level = 1;
    r.Recompute(0);
    r.slots[0].hp = r.slots[0].maxHp;
    r.slots[0].mp = r.slots[0].maxMp;
    r.slots[0].sp = r.slots[0].maxSp;
    return r;
}

// ─────────────────────────────────────────────────────────────────────────────
// 4) 奇术（level.dat 的 skillId）—— 替换 PreparePlayerForBattle 里写死靖仇的那段循环
// ─────────────────────────────────────────────────────────────────────────────
// 现有实现 MapScene.cpp:2665..2678：从 lv=1..playerLevel_ 扫 kCharChenJingchou 的 skillId。
// 改成：从 joinLevel..level 扫该 memberId 的表，去重、升序。
// 实测条数（L60 全学满）：靖仇 26 / 小雪 25 / 玉儿 18 / 张烈 17，四人合计去重 85 条。
inline int PartyLearnableSpells(int memberId, int level, int* outIds, int cap) {
    if (memberId < 0 || memberId >= kPartyMemberCount || outIds == nullptr || cap <= 0) return 0;
    const LevelRange& r = kLevelRanges[memberId];
    int n = 0;
    for (int lv = r.startLevel; lv <= level && lv <= kPartyMaxLevel; ++lv) {
        const int sid = r.data[lv - r.startLevel].skillId;
        if (sid == 0) continue;
        bool dup = false;
        for (int i = 0; i < n; ++i) {
            if (outIds[i] == sid) { dup = true; break; }
        }
        if (!dup && n < cap) outIds[n++] = sid;
    }
    return n;
}

// ─────────────────────────────────────────────────────────────────────────────
// 5) 存档映射（PartyV5 64 B，Saver.gen.h.proposal:86..108）
// ─────────────────────────────────────────────────────────────────────────────
//   PartyV5.charId   = slot.memberId + 1   （0 表示空槽；PartyV5 需要「空」的表示）
//   PartyV5.level    = slot.level
//   PartyV5.exp      = slot.exp
//   PartyV5.hp/mp/tp = slot.hp/mp/sp
//   PartyV5.max*     = slot.max*
//   PartyV5.str/end/intel/spd  = 等级表基准（**不存装备加成**，与现有 ApplyLevelStats 口径一致）
//   PartyV5.resist[] = slot.elem[]
//   PartyV5.inParty  = slot.inParty ? 1 : 0
//   PartyV5.status   = slot.statusBits（截 u16）
//   PartyV5.equip[4] = 武器/頭(或第二武器)/身/飾 —— 注意本作内存是 7 格，需要一次「7→4」折叠
//   PartyV5.magic[8] = 已学奇术 id 的前 8 条（溢出部分按需另开区，见 REPORT 的 UNKNOWN）
//
// 内存 7 格 → PartyV5 4 格 的折叠建议（不要随手丢格）：
//   equip[0]=武器(0)  equip[1]=第二位(1 頭)  equip[2]=身(2)  equip[3]=飾(5)
//   手(3)/足(4)/法寶(6) 三格 PartyV5 没有位置 → 要么扩 PartyV5（改存档版本号），
//   要么把 手/足/法寶 存进 reserved0/checksum 之外的新字段。这是落地前必须拍板的点。

// ─────────────────────────────────────────────────────────────────────────────
// 6) 已知未解 / 不要瞎猜的地方
// ─────────────────────────────────────────────────────────────────────────────
//   U1  力量→攻击、耐力→防御 只是「占位映射」（MapScene.cpp:2525 原注释），原版真公式未解。
//       intel(智慧) 目前在战斗里完全没有消费方。
//   U2  level.dat 的角色表到 60 级为止；61 级以上不存在。
//   U3  拓拔玉兒 L22 的 mp=665 是表内孤峰（L21=493 / L23=540），疑似数据异常，
//       本提案原样保留（verify_party.py A8 会报出来），不要自行「修」。
//   U4  加入/离队没有 opcode 证据（见 party_join_leave.md），本提案的 Join/Leave 只是内存接口。

}  // namespace tzh
