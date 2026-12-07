#pragma once
// ============================================================================
// SpriteAlias.proposal.h —— 草案，**不要**直接进 engine/src（本文件只读产出于
//   tools/data/stats/sprite_alias_probe/，需人工 review 后再合入）。
//
// 解决的问题：BattleSprites.gen.h 里下面 10 个 actor 的 `<actor>--*` 条目在
//   all_char.tsw 里一条都没有（flags = kBsMissing），战斗只能退回色块：
//     22, 24, 29, 43, 44, 223, 224, 225, 226, 227
//   它们其实都是“副本/强化/低等级/私用”型 actor，图挂在别的 actor 编号下。
//
// 用法（示例）：
//   if (auto* a = tzh::findSpriteAlias(actor)) { idle = a->seqIdle; atk = a->seqAttack; }
//   else { ...原来的 kBsMissing 回退... }
//
// 置信度见 findings.md：实测 7 条（22/29/43/223/224/226/227），推断 2 条（24/44），
// 未解 1 条（225 邪屍骷髏，seqIdle = -1）。
// ============================================================================

namespace tzh {

struct CompiledSpriteAlias {
  int actor;
  int seqIdle;         // 待机（源 actor 的 36 槽，缺失时退到 40）；-1 = 未解
  int seqAttack;       // 攻击（源 actor 的 40 槽）；-1 = 未解
  const char* evidence;
};

static const CompiledSpriteAlias kCompiledSpriteAliases[] = {
    {22, 1814, 1816, "同名同人 斛律安(強)->斛律安；无 022--* 条目"},
    {24, 310, 311, "act 记录与 203 飛賊王 逐字节相同(666B)；图像=黑衣窃贼 推断"},
    {29, 228, 229, "同名 刑天；battle.ffd 场景仙翁刑天 已实测 111--40"},
    {43, 1218, 1219, "同族 鮫精 第二次遭遇；042--36 图像为鮫魚人形"},
    {44, 292, 293, "仅名字含「虎」；204 虎 首帧无鬼屍特征 推断(弱)"},
    {223, 150, 151, "图鉴描述与 190 瘧鬼 逐字相同(青瘧鬼)"},
    {224, 167, 168, "乾麑子--低等級 同名 194 乾麑子；act 长度同为 506B"},
    {226, 471, 472, "act 记录与 154 石骨飛魚 逐字节相同(666B)；图像为有翼火色鱼魔"},
    {227, 98, 99, "同名 北斗星君；act 记录与 103 逐字节相同(772B)"},
    // 未解：225 邪屍骷髏 —— TSW 中找不任何匹配精灵，保持 kBsMissing 回退。
    {225, -1, -1, "未解：无候选（见 findings.md）"},
};

static const int kCompiledSpriteAliasCount =
    sizeof(kCompiledSpriteAliases) / sizeof(kCompiledSpriteAliases[0]);

inline const CompiledSpriteAlias* findSpriteAlias(int actor) {
  for (int i = 0; i < kCompiledSpriteAliasCount; ++i) {
    if (kCompiledSpriteAliases[i].actor == actor &&
        kCompiledSpriteAliases[i].seqIdle >= 0) {
      return &kCompiledSpriteAliases[i];
    }
  }
  return nullptr;
}

}  // namespace tzh
