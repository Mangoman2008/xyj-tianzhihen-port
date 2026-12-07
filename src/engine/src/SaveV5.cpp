// SaveV5.cpp —— 实现见 SaveV5.h 顶部说明。
//
// 本文件是提案版本（v6 盘面）。与 v5 的实现差异集中在四处：
//   1. SaveV6Write：多计数校验 + 尾区清零 + money 镜像同步 + 攻防加成清零；
//   2. SaveV6ReadEx：v6 解析 + v5 自动迁移两条路；
//   3. MigrateSaveV5ToV6：v5 盘面 → v6（迁移规则见 MERGE.md §4）；
//   4. MigrateSaveV4：v4 文本 → v6（装备 7 槽现在能全部落位，不再降级进背包）。
#include "SaveV5.h"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__) || defined(__OHOS__)
#include <unistd.h>
#endif

namespace xyj {
namespace save {
namespace {

thread_local std::string g_lastError;

void SetError(const std::string& msg) { g_lastError = msg; }

std::string Hex32(uint32_t v) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "0x%08X", v);
  return std::string(buf);
}

const std::array<uint32_t, 256>& CrcTable() {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      }
      t[i] = c;
    }
    return t;
  }();
  return table;
}

bool HostIsLittleEndian() {
  const uint16_t probe = 1;
  return *reinterpret_cast<const uint8_t*>(&probe) == 1;
}

void AddWarning(std::string* warnings, const std::string& text) {
  if (warnings == nullptr) return;
  if (!warnings->empty()) warnings->push_back('\n');
  warnings->append(text);
}

void ParseIntList(const char* value, std::vector<int>* out) {
  const char* p = value;
  while (*p != 0) {
    while (*p == ' ' || *p == '\t' || *p == ',') ++p;
    if (*p == 0) break;
    char* end = nullptr;
    const long n = std::strtol(p, &end, 10);
    if (end == p) {
      ++p;  // 非数字字符：跳过，别死循环
      continue;
    }
    out->push_back(static_cast<int>(n));
    p = end;
  }
}

// 把 src 拷到 dst 的 NUL 结尾字符串（dst 至少 n 字节；超长截断但保留结尾 0）。
void CopyName(char* dst, size_t n, const char* src) {
  if (dst == nullptr || n == 0) return;
  size_t i = 0;
  if (src != nullptr) {
    for (; i + 1 < n && src[i] != 0; ++i) dst[i] = src[i];
  }
  dst[i] = 0;
}

// 打开并整文件读入。失败时设置 LastError。
bool ReadWholeFile(const std::string& path, std::vector<uint8_t>* out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) {
    SetError("cannot open " + path + ": " + std::strerror(errno));
    return false;
  }
  if (std::fseek(f, 0, SEEK_END) != 0) {
    std::fclose(f);
    SetError("fseek(END) failed for " + path);
    return false;
  }
  const long fileSize = std::ftell(f);
  if (fileSize < 0) {
    std::fclose(f);
    SetError("ftell failed for " + path);
    return false;
  }
  std::rewind(f);
  out->assign(static_cast<size_t>(fileSize), 0);
  const size_t got = out->empty() ? 0 : std::fread(out->data(), 1, out->size(), f);
  std::fclose(f);
  if (got != out->size()) {
    SetError("short read for " + path + " (" + std::to_string(got) + "/" +
             std::to_string(out->size()) + " B)");
    return false;
  }
  return true;
}

// 校验一段计数是否在容量内；越界设置 LastError 并返回 false。
bool CheckCap(const char* what, uint32_t value, uint32_t cap) {
  if (value > cap) {
    SetError(std::string("count out of range: ") + what + "=" + std::to_string(value) +
             " > capacity " + std::to_string(cap));
    return false;
  }
  return true;
}

// ---- v5 盘面解析（只在 SaveV6ReadEx 的 legacy 分支里用） ----
bool ParseV5AndMigrate(const std::vector<uint8_t>& whole, SaveV6* out, std::string* warnings) {
  if (whole.size() < sizeof(legacy::SaveHeaderV5)) {
    SetError("v5 save too small (" + std::to_string(whole.size()) + " B < 128 B header)");
    return false;
  }
  legacy::SaveHeaderV5 h;
  std::memcpy(&h, whole.data(), sizeof(h));
  if (h.magic != kMagicLegacy) {
    SetError("bad magic " + Hex32(h.magic) + " (expected v5 " + Hex32(kMagicLegacy) +
             " or v6 " + Hex32(kMagic) + ")");
    return false;
  }
  if (h.version != kVersionLegacy) {
    SetError("v5 header version mismatch: " + std::to_string(h.version));
    return false;
  }
  if (h.headerSize != 128) {
    SetError("v5 headerSize mismatch: " + std::to_string(h.headerSize) + " != 128");
    return false;
  }
  if (h.flagBytes != kFlagBytes) {
    SetError("v5 flagBytes mismatch: " + std::to_string(h.flagBytes) + " != " +
             std::to_string(kFlagBytes));
    return false;
  }
  if (h.varCount != kVarCount) {
    SetError("v5 varCount mismatch: " + std::to_string(h.varCount));
    return false;
  }
  if (h.partyCount != kPartyCount) {
    SetError("v5 partyCount mismatch: " + std::to_string(h.partyCount));
    return false;
  }
  if (h.invCount != kInvCapacity) {
    SetError("v5 invCount mismatch: " + std::to_string(h.invCount));
    return false;
  }
  if (h.ghostCount != kGhostCount) {
    SetError("v5 ghostCount mismatch: " + std::to_string(h.ghostCount));
    return false;
  }
  if (h.totalSize != legacy::kFileBytesV5) {
    SetError("v5 totalSize " + std::to_string(h.totalSize) + " != " +
             std::to_string(legacy::kFileBytesV5));
    return false;
  }
  if (whole.size() != legacy::kFileBytesV5) {
    SetError("v5 actual file size " + std::to_string(whole.size()) + " != 42616");
    return false;
  }
  if (h.thumbBytes != 0 && h.thumbBytes != kThumbBytes) {
    SetError("v5 thumbBytes must be 0 or 38400, got " + std::to_string(h.thumbBytes));
    return false;
  }
  if (h.thumbBytes != 0 && (h.thumbW != kThumbW || h.thumbH != kThumbH)) {
    SetError("v5 thumbnail geometry mismatch");
    return false;
  }

  // CRC：覆盖整个 42616 B，crc32 字段按 0 计。
  std::vector<uint8_t> copy(whole);
  std::memset(copy.data() + offsetof(legacy::SaveHeaderV5, crc32), 0, sizeof(uint32_t));
  const uint32_t computed = Crc32(copy.data(), copy.size());
  if (computed != h.crc32) {
    SetError("v5 CRC mismatch: stored " + Hex32(h.crc32) + ", computed " + Hex32(computed));
    return false;
  }

  legacy::SaveV5 in;
  std::memcpy(&in, whole.data(), sizeof(in));
  return MigrateSaveV5ToV6(in, out, warnings);
}

// ---- v6 盘面解析 ----
bool ParseV6(const std::vector<uint8_t>& whole, SaveV6* out, std::string* warnings) {
  if (whole.size() < kHeaderSize) {
    SetError("v6 save too small (" + std::to_string(whole.size()) + " B < 160 B header)");
    return false;
  }
  SaveHeaderV6 h;
  std::memcpy(&h, whole.data(), sizeof(h));
  if (h.magic != kMagic) {
    SetError("bad magic " + Hex32(h.magic) + " (expected " + Hex32(kMagic) + " = 'XYJ6')");
    return false;
  }
  if (h.version != kVersion) {
    SetError("v6 header version mismatch: " + std::to_string(h.version) + " != " +
             std::to_string(kVersion));
    return false;
  }
  if (h.headerSize != kHeaderSize) {
    SetError("v6 headerSize mismatch: " + std::to_string(h.headerSize) + " != " +
             std::to_string(kHeaderSize));
    return false;
  }
  if (h.flagBytes != kFlagBytes || h.varCount != kVarCount || h.ghostCount != kGhostCount) {
    SetError("v6 capacity fields mismatch (flagBytes/varCount/ghostCount)");
    return false;
  }
  if (!CheckCap("partyCount", h.partyCount, kPartyCount)) return false;
  if (!CheckCap("invCount", h.invCount, kInvCapacity)) return false;
  if (!CheckCap("roleCount", h.roleCount, kRoleCapacity)) return false;
  if (!CheckCap("musicCount", h.musicCount, kMusicCapacity)) return false;
  if (!CheckCap("fameBytes", h.fameBytes, kFameCapacity)) return false;
  if (h.roleCapacity != kRoleCapacity || h.musicCapacity != kMusicCapacity ||
      h.skillCapacity != kSkillCapacity) {
    SetError("v6 declared capacities mismatch (role/music/skill)");
    return false;
  }
  if (h.totalSize != kFileBytes) {
    SetError("v6 totalSize " + std::to_string(h.totalSize) + " != " + std::to_string(kFileBytes));
    return false;
  }
  if (whole.size() != kFileBytes) {
    SetError("v6 actual file size " + std::to_string(whole.size()) + " != " +
             std::to_string(kFileBytes));
    return false;
  }
  if (h.thumbBytes != 0 && h.thumbBytes != kThumbBytes) {
    SetError("v6 thumbBytes must be 0 or 38400, got " + std::to_string(h.thumbBytes));
    return false;
  }
  if (h.thumbBytes != 0 && (h.thumbW != kThumbW || h.thumbH != kThumbH)) {
    SetError("v6 thumbnail geometry mismatch");
    return false;
  }

  std::vector<uint8_t> copy(whole);
  std::memset(copy.data() + offsetof(SaveHeaderV6, crc32), 0, sizeof(uint32_t));
  const uint32_t computed = Crc32(copy.data(), copy.size());
  if (computed != h.crc32) {
    SetError("v6 CRC mismatch: stored " + Hex32(h.crc32) + ", computed " + Hex32(computed) +
             " (file corrupt)");
    return false;
  }

  SaveV6 tmp;
  std::memcpy(&tmp, whole.data(), sizeof(tmp));
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    if (!CheckCap(("skills[" + std::to_string(i) + "].count").c_str(), tmp.skills[i].count,
                  kSkillCapacity)) {
      return false;
    }
  }
  // money：vars[0] 是唯一真源。镜像不一致时以 vars[0] 为准（并告知调用方）。
  const uint32_t wantMoney = static_cast<uint32_t>(tmp.vars[0]);
  if (tmp.header.money != wantMoney) {
    AddWarning(warnings, "money 镜像 (" + std::to_string(tmp.header.money) +
                             ") 与 vars[0] (" + std::to_string(tmp.vars[0]) +
                             ") 不一致；以 vars[0] 为准（v6 单一真源）");
    tmp.header.money = wantMoney;
  }
  *out = tmp;
  return true;
}

}  // namespace

uint32_t Crc32(const void* data, size_t n) {
  const auto& table = CrcTable();
  uint32_t crc = 0xFFFFFFFFu;
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) {
    crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

const char* SaveV6LastError() { return g_lastError.c_str(); }

void SaveV6ClearError() { g_lastError.clear(); }

void ClampGhostStats(GhostObjectV5* g) {
  if (g == nullptr) return;
  // sav_format.md §10.1：T1/T2 <= 500，T3/T4/T5/T6 <= 100。
  if (g->wit > 100u) g->wit = 100u;
  if (g->lingli > 500u) g->lingli = 500u;
  if (g->strength > 500u) g->strength = 500u;
  if (g->jingpo > 100u) g->jingpo = 100u;
  if (g->wisdom > 100u) g->wisdom = 100u;
  if (g->agility > 100u) g->agility = 100u;
}

bool ImportGhostBlockRaw(const uint8_t* raw344, GhostBlockV5* out) {
  if (raw344 == nullptr || out == nullptr) return false;
  std::memcpy(out, raw344, kGhostBlockSize);
  return true;
}

bool ExportGhostBlockRaw(const GhostBlockV5& in, uint8_t* raw344) {
  if (raw344 == nullptr) return false;
  std::memcpy(raw344, &in, kGhostBlockSize);
  return true;
}

void InitSaveV6(SaveV6* s) {
  if (s == nullptr) return;
  std::memset(s, 0, sizeof(*s));
  s->header.magic = kMagic;
  s->header.version = kVersion;
  s->header.headerSize = kHeaderSize;
  s->header.totalSize = kFileBytes;
  s->header.flagBytes = kFlagBytes;
  s->header.varCount = kVarCount;
  s->header.partyCount = kPartyCount;
  s->header.invCount = 0;
  s->header.ghostCount = kGhostCount;
  s->header.thumbBytes = kThumbBytes;
  s->header.thumbW = kThumbW;
  s->header.thumbH = kThumbH;
  s->header.roleCapacity = kRoleCapacity;
  s->header.musicCapacity = kMusicCapacity;
  s->header.skillCapacity = kSkillCapacity;
  s->header.dataFlags = kDataFlagThumb565;
}

bool SaveV6Write(const std::string& path, const SaveV6& s) {
  SaveV6ClearError();
  if (path.empty()) {
    SetError("SaveV6Write: empty path");
    return false;
  }
  if (!HostIsLittleEndian()) {
    SetError("SaveV6Write: host is not little-endian; format is defined little-endian");
    return false;
  }

  // ---- 计数校验（越界直接失败，不静默截断） ----
  if (!CheckCap("partyCount", s.header.partyCount, kPartyCount)) return false;
  if (!CheckCap("invCount", s.header.invCount, kInvCapacity)) return false;
  if (!CheckCap("roleCount", s.header.roleCount, kRoleCapacity)) return false;
  if (!CheckCap("musicCount", s.header.musicCount, kMusicCapacity)) return false;
  if (!CheckCap("fameBytes", s.header.fameBytes, kFameCapacity)) return false;
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    if (!CheckCap(("skills[" + std::to_string(i) + "].count").c_str(), s.skills[i].count,
                  kSkillCapacity)) {
      return false;
    }
  }
  if (s.header.thumbBytes != 0 && s.header.thumbBytes != kThumbBytes) {
    SetError("SaveV6Write: thumbBytes must be 0 or 38400, got " +
             std::to_string(s.header.thumbBytes));
    return false;
  }

  SaveV6 tmp;
  std::memcpy(&tmp, &s, sizeof(tmp));

  // ---- 固定头字段：不信调用方传进来的脏值 ----
  tmp.header.magic = kMagic;
  tmp.header.version = kVersion;
  tmp.header.headerSize = kHeaderSize;
  tmp.header.totalSize = kFileBytes;
  tmp.header.flagBytes = kFlagBytes;
  tmp.header.varCount = kVarCount;
  tmp.header.ghostCount = kGhostCount;
  tmp.header.thumbW = kThumbW;
  tmp.header.thumbH = kThumbH;
  tmp.header.roleCapacity = kRoleCapacity;
  tmp.header.musicCapacity = kMusicCapacity;
  tmp.header.skillCapacity = kSkillCapacity;

  // money 镜像 + dataFlags
  SyncMoneyMirror(&tmp);
  if (tmp.header.thumbBytes != 0) {
    tmp.header.dataFlags |= kDataFlagThumb565;
  } else {
    tmp.header.dataFlags &= ~kDataFlagThumb565;
  }
  if (tmp.header.roleCount > 0) {
    tmp.header.dataFlags |= kDataFlagRoleTable;
  } else {
    tmp.header.dataFlags &= ~kDataFlagRoleTable;
  }

  if (tmp.header.thumbBytes == 0) {
    std::memset(tmp.thumbnail, 0, sizeof(tmp.thumbnail));  // 无图：显式清零
  }
  for (uint32_t i = 0; i < kGhostCount; ++i) {
    ClampGhostStats(&tmp.ghost[i].object);
  }
  // 原版行为：【原版】save-format.md L13「角色记录 +0x26 起 4 字节清零」。
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    tmp.party[i].attackBonus = 0;
    tmp.party[i].defenseBonus = 0;
  }
  // 提示文字强制 NUL 结尾（调用方可能填满 0x40 个字节）。
  tmp.promptTown[kPromptBytes - 1] = 0;
  tmp.promptExit[kPromptBytes - 1] = 0;

  // ---- 计数之外的定长容量区清零：让「同一逻辑存档」写出的字节确定 ----
  if (tmp.header.roleCount < kRoleCapacity) {
    std::memset(&tmp.roles[tmp.header.roleCount], 0,
                sizeof(RoleEntryV6) * (kRoleCapacity - tmp.header.roleCount));
  }
  if (tmp.header.musicCount < kMusicCapacity) {
    std::memset(&tmp.music[tmp.header.musicCount], 0,
                sizeof(MusicEntryV6) * (kMusicCapacity - tmp.header.musicCount));
  }
  if (tmp.header.invCount < kInvCapacity) {
    std::memset(&tmp.inventory[tmp.header.invCount], 0,
                sizeof(InventoryEntryV6) * (kInvCapacity - tmp.header.invCount));
  }
  if (tmp.header.fameBytes < kFameCapacity) {
    std::memset(&tmp.unknownFame[tmp.header.fameBytes], 0,
                kFameCapacity - tmp.header.fameBytes);
  }
  if (tmp.header.partyCount < kPartyCount) {
    std::memset(&tmp.party[tmp.header.partyCount], 0,
                sizeof(PartyV6) * (kPartyCount - tmp.header.partyCount));
    std::memset(&tmp.equipment[tmp.header.partyCount], 0,
                sizeof(uint16_t) * kEquipSlots * (kPartyCount - tmp.header.partyCount));
    std::memset(&tmp.names[tmp.header.partyCount], 0,
                sizeof(RoleNameV6) * (kPartyCount - tmp.header.partyCount));
  }
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    if (tmp.skills[i].count < kSkillCapacity) {
      std::memset(&tmp.skills[i].ids[tmp.skills[i].count], 0,
                  sizeof(uint16_t) * (kSkillCapacity - tmp.skills[i].count));
    }
  }

  // CRC 覆盖整个文件，计算时把 crc32 字段本身按 0 计。
  tmp.header.crc32 = 0;
  tmp.header.crc32 = Crc32(&tmp, sizeof(tmp));

  const std::string tmpPath = path + ".tmp";
  FILE* f = std::fopen(tmpPath.c_str(), "wb");
  if (f == nullptr) {
    SetError("SaveV6Write: cannot open " + tmpPath + ": " + std::strerror(errno));
    return false;
  }
  bool ok = std::fwrite(&tmp, 1, sizeof(tmp), f) == sizeof(tmp);
  if (ok) ok = std::fflush(f) == 0;
#if !defined(_MSC_VER)
  if (ok) {
    const int fd = fileno(f);
    if (fd >= 0) ok = fsync(fd) == 0;
  }
#endif
  if (std::fclose(f) != 0) ok = false;
  if (!ok) {
    const int e = errno;
    std::remove(tmpPath.c_str());
    SetError("SaveV6Write: write/fsync failed for " + tmpPath + ": " + std::strerror(e));
    return false;
  }
  if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
    const int e = errno;
    std::remove(tmpPath.c_str());
    SetError("SaveV6Write: rename " + tmpPath + " -> " + path + " failed: " +
             std::strerror(e));
    return false;
  }
  return true;
}

bool SaveV6ReadEx(const std::string& path, SaveV6* out, std::string* warnings) {
  SaveV6ClearError();
  if (out == nullptr) {
    SetError("SaveV6Read: out == nullptr");
    return false;
  }
  if (path.empty()) {
    SetError("SaveV6Read: empty path");
    return false;
  }
  if (!HostIsLittleEndian()) {
    SetError("SaveV6Read: host is not little-endian; format is defined little-endian");
    return false;
  }
  if (warnings != nullptr) warnings->clear();

  std::vector<uint8_t> whole;
  if (!ReadWholeFile(path, &whole)) return false;
  if (whole.size() < sizeof(uint32_t)) {
    SetError("SaveV6Read: file too small (" + std::to_string(whole.size()) + " B)");
    return false;
  }
  uint32_t magic = 0;
  std::memcpy(&magic, whole.data(), sizeof(magic));
  if (magic == kMagicLegacy) {
    return ParseV5AndMigrate(whole, out, warnings);
  }
  if (magic != kMagic) {
    SetError("SaveV6Read: bad magic " + Hex32(magic) + " (expected " + Hex32(kMagic) +
             " = 'XYJ6' or " + Hex32(kMagicLegacy) + " = 'XYJ5')");
    return false;
  }
  return ParseV6(whole, out, warnings);
}

bool MigrateSaveV5ToV6(const legacy::SaveV5& in, SaveV6* out, std::string* warnings) {
  if (out == nullptr) {
    SetError("MigrateSaveV5ToV6: out == nullptr");
    return false;
  }
  if (warnings != nullptr) warnings->clear();
  // 只接受「真正的 v5 盘面」：防止把 memset 过的空结构当成存档迁移。
  if (in.header.magic != kMagicLegacy) {
    SetError("MigrateSaveV5ToV6: bad legacy magic " + Hex32(in.header.magic) + " (expected " +
             Hex32(kMagicLegacy) + ")");
    return false;
  }
  if (in.header.version != kVersionLegacy || in.header.headerSize != 128) {
    SetError("MigrateSaveV5ToV6: not a v5 header (version=" +
             std::to_string(in.header.version) + ", headerSize=" +
             std::to_string(in.header.headerSize) + ")");
    return false;
  }

  SaveV6 tmp;
  InitSaveV6(&tmp);

  // ---- 头（同位字段直接搬） ----
  tmp.header.scene = in.header.scene;
  tmp.header.x = in.header.x;
  tmp.header.y = in.header.y;
  tmp.header.playtimeSec = in.header.playtimeSec;
  tmp.header.saveTimeUnix = in.header.saveTimeUnix;
  tmp.header.facing = in.header.facing;
  tmp.header.zhHans = in.header.zhHans;
  tmp.header.flagsVersion = in.header.flagsVersion;
  tmp.header.thumbBytes = in.header.thumbBytes;
  tmp.header.thumbW = in.header.thumbW;
  tmp.header.thumbH = in.header.thumbH;
  std::memcpy(tmp.header.playerName, in.header.playerName, sizeof(tmp.header.playerName));
  std::memcpy(tmp.flags, in.flags, sizeof(tmp.flags));
  std::memcpy(tmp.vars, in.vars, sizeof(tmp.vars));

  // ---- money：v5 独立字段 → vars[0]（原版金钱 = 变量 0） ----
  tmp.vars[0] = in.vars[0];
  if (in.header.money != 0 && in.vars[0] == 0) {
    tmp.vars[0] = static_cast<int32_t>(in.header.money);
    AddWarning(warnings, "money: v5 独立字段 " + std::to_string(in.header.money) +
                             " → 迁移到 vars[0]（原版金钱 = 变量 0）");
  } else if (in.header.money != 0 && in.vars[0] != 0 &&
             static_cast<uint32_t>(in.vars[0]) != in.header.money) {
    AddWarning(warnings, "money: v5 header.money=" + std::to_string(in.header.money) +
                             " 与 vars[0]=" + std::to_string(in.vars[0]) +
                             " 冲突；以 vars[0] 为准，header.money 丢弃");
  }
  SyncMoneyMirror(&tmp);

  // ---- 队伍记录 ----
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    const legacy::PartyV5& p = in.party[i];
    PartyV6& q = tmp.party[i];
    q.totalExp = static_cast<int32_t>(p.exp);  // v5 的 exp 语义 = 原版 +0x00 總經驗
    q.hp = static_cast<int16_t>(p.hp);
    q.mp = static_cast<int16_t>(p.mp);
    q.tp = static_cast<int16_t>(p.tp);
    q.maxHp = static_cast<int16_t>(p.maxHp);
    q.maxMp = static_cast<int16_t>(p.maxMp);
    q.maxTp = static_cast<int16_t>(p.maxTp);
    q.str = static_cast<int16_t>(p.str);
    q.end = static_cast<int16_t>(p.end);
    q.intel = static_cast<int16_t>(p.intel);
    q.spd = static_cast<int16_t>(p.spd);
    q.status = p.status;
    q.charId = p.charId;
    q.inParty = p.inParty;
    if (p.level > 0xFF) {
      AddWarning(warnings, "party[" + std::to_string(i) + "].level=" + std::to_string(p.level) +
                               " > 255，按 255 截断（原版 level 是 u8）");
    }
    q.level = static_cast<uint8_t>(p.level > 0xFF ? 0xFF : p.level);
    for (int k = 0; k < 5; ++k) q.resist[k] = p.resist[k];  // 只懂 5 个；其余 0
    // v5 4 槽 → v6 16 槽：0/1/2 保持，第 4 个（饰品）落 7（原版 FirstAccessorySlot）。
    tmp.equipment[i][0] = p.equip[0];
    tmp.equipment[i][1] = p.equip[1];
    tmp.equipment[i][2] = p.equip[2];
    tmp.equipment[i][7] = p.equip[3];
    // v5 magic[8] → v6 变长表（丢 0，保持顺序）
    uint16_t n = 0;
    for (int k = 0; k < 8; ++k) {
      if (p.magic[k] != 0 && n < kSkillCapacity) tmp.skills[i].ids[n++] = p.magic[k];
    }
    tmp.skills[i].count = n;
    if (n == 8) {
      AddWarning(warnings, "party[" + std::to_string(i) +
                               "].magic 占满 v5 的 8 槽，可能已截断（v5 无计数，无法判断）");
    }
    // v5 单名 → v6 三段名：无法可靠拆姓/名，整串放 given（显示仍是全名）。
    CopyName(tmp.names[i].given, sizeof(tmp.names[i].given), in.partyName[i]);
  }
  tmp.header.partyCount = kPartyCount;
  AddWarning(warnings,
             "party: v5 装备 4 槽 → v6 16 槽（0,1,2,7）；映射 INFERRED（v5 槽语义本身未证实）");
  AddWarning(warnings, "party: v5 单名 → v6 三段名，整串放进 given；姓/小名为空");
  AddWarning(warnings, "party: v6 新增 totalExp(=v5 exp)/exp/默契/反应/异常命中/闪躲/11 抗性/"
                       "攻防加成，v5 没有 → 多为 0（exp、默契、反应等）");

  // ---- 背包（4 B → 6 B；pending 置 0） ----
  for (uint32_t i = 0; i < kInvCapacity; ++i) {
    tmp.inventory[i].itemId = in.inventory[i].itemId;
    tmp.inventory[i].count = in.inventory[i].count;
    tmp.inventory[i].pending = 0;
  }
  tmp.header.invCount = kInvCapacity;

  // ---- 符鬼 / 地名 / 缩略图 ----
  std::memcpy(tmp.ghost, in.ghost, sizeof(tmp.ghost));
  std::memcpy(tmp.sceneName, in.sceneName, sizeof(tmp.sceneName));
  std::memcpy(tmp.thumbnail, in.thumbnail, sizeof(tmp.thumbnail));

  // ---- v5 完全没有的段：给出明确告警（不静默丢） ----
  tmp.clock = 0;
  tmp.mapState.leaderId = 0;
  for (uint32_t i = 0; i < kPartyCount; ++i) {
    if (in.party[i].inParty != 0) {
      tmp.mapState.leaderId = in.party[i].charId;
      break;
    }
  }
  tmp.mapState.direction = in.header.facing;
  tmp.header.roleCount = 0;
  tmp.header.musicCount = 0;
  tmp.header.fameBytes = 0;
  tmp.returnPoint.map = 0;  // 原版语义：地图 0 = 用当前地图/位置
  AddWarning(warnings,
             "缺少段（v5 没有，保持默认）：时钟=0；maps.dat 角色表(roleCount=0)；场景音乐"
             "(musicCount=0)；返回点(map=0)；战斗块=0；名声=0；震动=0；两段提示文字=空。"
             "读档后这些会沿用 maps.dat / 新游戏默认值。");
  AddWarning(warnings,
             "NPC 连续性：v5 档没有角色表，NPC 走位/角色变量(0xC5..0xCA)不会恢复；"
             "这是 v5 的结构性缺失，不是迁移 bug");

  *out = tmp;
  return true;
}

bool MigrateSaveV4(const std::string& v4Text, float cellW, float cellH, SaveV6* out,
                   std::string* warnings) {
  SaveV6ClearError();
  if (out == nullptr) {
    SetError("MigrateSaveV4: out == nullptr");
    return false;
  }
  if (warnings != nullptr) warnings->clear();
  if (!(cellW > 0.0f) || !(cellH > 0.0f)) {
    cellW = 8.0f;
    cellH = 8.0f;
    AddWarning(warnings, "cellW/cellH invalid, fallback to 8.0/8.0 (position may drift)");
  }

  InitSaveV6(out);
  // v4 没有缩略图：thumbBytes=0 明确表示「无图」，写档时会把 38400 B 图像块清零。
  out->header.thumbBytes = 0;

  int mapId = 0;
  float gridX = 0.0f;
  float gridY = 0.0f;
  int dir = 0;
  unsigned flags32 = 0;
  bool haveMap = false;
  bool havePos = false;
  bool haveDir = false;
  bool haveFlags = false;
  bool zhHans = false;
  std::vector<int> equip;
  std::vector<int> party;
  std::vector<std::pair<int, int>> inv;

  size_t pos = 0;
  bool firstLine = true;
  while (pos <= v4Text.size()) {
    size_t end = v4Text.find('\n', pos);
    if (end == std::string::npos) end = v4Text.size();
    std::string line = v4Text.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();

    size_t b = 0;
    while (b < line.size() && (line[b] == ' ' || line[b] == '\t')) ++b;
    if (b == line.size()) {
      if (end == v4Text.size()) break;
      continue;
    }
    line.erase(0, b);

    if (firstLine) {
      firstLine = false;
      if (line != "v4" && line != "v3") {
        SetError("MigrateSaveV4: not a v4 save (first line is '" + line +
                 "', expected 'v4')");
        return false;
      }
      if (line == "v3") AddWarning(warnings, "source is v3; treated as v4 (same key set)");
      if (end == v4Text.size()) break;
      continue;
    }

    size_t sep = line.find_first_of(" \t");
    std::string key = (sep == std::string::npos) ? line : line.substr(0, sep);
    std::string value;
    if (sep != std::string::npos) {
      size_t v = line.find_first_not_of(" \t", sep);
      if (v != std::string::npos) value = line.substr(v);
    }
    if (sep == std::string::npos) {
      if (end == v4Text.size()) break;
      continue;
    }

    if (key == "map") {
      if (std::sscanf(value.c_str(), "%d", &mapId) == 1) haveMap = true;
    } else if (key == "pos") {
      if (std::sscanf(value.c_str(), "%f %f", &gridX, &gridY) == 2) havePos = true;
    } else if (key == "dir") {
      if (std::sscanf(value.c_str(), "%d", &dir) == 1) haveDir = true;
    } else if (key == "zh") {
      zhHans = (value.rfind("hans", 0) == 0);
    } else if (key == "flags") {
      if (std::sscanf(value.c_str(), "%u", &flags32) == 1) haveFlags = true;
    } else if (key == "equip") {
      ParseIntList(value.c_str(), &equip);
    } else if (key == "inv") {
      const char* q = value.c_str();
      while (*q != 0) {
        while (*q == ' ' || *q == '\t' || *q == ',') ++q;
        if (*q == 0) break;
        int id = 0;
        bool got = false;
        while (*q >= '0' && *q <= '9') {
          id = id * 10 + (*q - '0');
          ++q;
          got = true;
        }
        if (*q == ':') ++q;
        int cnt = 0;
        while (*q >= '0' && *q <= '9') {
          cnt = cnt * 10 + (*q - '0');
          ++q;
          got = true;
        }
        if (got && id > 0 && cnt > 0) inv.emplace_back(id, cnt);
        while (*q != 0 && *q != ' ' && *q != '\t') ++q;
      }
    } else if (key == "party") {
      ParseIntList(value.c_str(), &party);
    } else {
      AddWarning(warnings, "unknown v4 key '" + key + "' ignored (no v6 field)");
    }

    if (end == v4Text.size()) break;
  }
  if (firstLine) {
    SetError("MigrateSaveV4: empty input");
    return false;
  }

  // ---- 头 ----
  if (haveMap && mapId > 0) {
    out->header.scene = static_cast<uint32_t>(mapId);
  } else {
    AddWarning(warnings, "v4 without valid 'map'; header.scene = 0");
  }
  if (havePos) {
    const double px = static_cast<double>(gridX) * static_cast<double>(cellW);
    const double py = static_cast<double>(gridY) * static_cast<double>(cellH);
    if (!std::isfinite(px) || !std::isfinite(py)) {
      AddWarning(warnings, "v4 'pos' is not finite (nan/inf); header.x/y = 0");
    } else {
      const double kMin = static_cast<double>(INT32_MIN);
      const double kMax = static_cast<double>(INT32_MAX);
      out->header.x =
          static_cast<int32_t>(std::llround(px < kMin ? kMin : (px > kMax ? kMax : px)));
      out->header.y =
          static_cast<int32_t>(std::llround(py < kMin ? kMin : (py > kMax ? kMax : py)));
      out->mapState.gridX = static_cast<int32_t>(std::llround(gridX));
      out->mapState.gridY = static_cast<int32_t>(std::llround(gridY));
    }
  } else {
    AddWarning(warnings, "v4 without 'pos'; header.x/y = 0");
  }
  if (haveDir) {
    out->header.facing = static_cast<uint8_t>(dir < 0 ? 0 : (dir > 255 ? 255 : dir));
    out->mapState.direction = static_cast<int16_t>(out->header.facing);
  }
  out->header.zhHans = zhHans ? 1u : 0u;
  out->header.flagsVersion = 0;  // 自研旧编号空间
  out->header.saveTimeUnix = static_cast<uint32_t>(std::time(nullptr));

  // ---- 32 位旗标 ----
  if (haveFlags) {
    for (int i = 0; i < 32; ++i) {
      if (((flags32 >> i) & 1u) != 0) FlagSet(out, i, true);
    }
    AddWarning(warnings,
               "v4 stores only 32 flag bits; flags 32..8191 are zero. "
               "flagsVersion=0 marks the legacy 3700+N numbering (needs remap before merging "
               "with original-save flags)");
  }

  // ---- 装备：v4 7 槽（武器/頭/身/手/足/飾/法寶）→ v6 16 槽，全部有位置 ----
  // 原版槽位语义（【它的实现】party.h:118-124）：0 武器、1..6 护甲类、7/8 法寶/飾品、9/10 计数/守卫。
  static const int kEquipDst[7] = {0, 1, 2, 3, 4, 7, 8};
  static const char* kEquipName[7] = {"武器", "頭", "身", "手", "足", "飾", "法寶"};
  for (size_t i = 0; i < equip.size() && i < 7; ++i) {
    const int id = equip[i];
    if (id <= 0) continue;
    if (id > 0xFFFF) AddWarning(warnings, "equip id > 65535 truncated to 65535");
    const int dst = kEquipDst[i];
    out->equipment[0][dst] = static_cast<uint16_t>(id > 0xFFFF ? 0xFFFF : id);
  }
  if (equip.size() > 7) {
    AddWarning(warnings, "v4 equip has " + std::to_string(equip.size()) +
                             " values; only first 7 understood, extra dropped");
  }
  for (size_t i = 0; i < 7; ++i) {
    if (i < equip.size() && equip[i] > 0) {
      AddWarning(warnings, std::string("equip: v4 ") + kEquipName[i] + " → v6 slot " +
                               std::to_string(kEquipDst[i]));
    }
  }

  // ---- 背包 ----
  size_t invDropped = 0;
  size_t invNext = 0;
  auto pushInventory = [&](int id, int count) {
    if (id <= 0 || count <= 0) return;
    if (invNext >= kInvCapacity) {
      ++invDropped;
      return;
    }
    if (id > 0xFFFF) {
      AddWarning(warnings, "inventory item id " + std::to_string(id) + " > 65535 truncated");
    }
    out->inventory[invNext].itemId = static_cast<uint16_t>(id > 0xFFFF ? 0xFFFF : id);
    out->inventory[invNext].count = static_cast<uint16_t>(count > 0xFFFF ? 0xFFFF : count);
    if (count > 0xFFFF) {
      AddWarning(warnings, "inventory count " + std::to_string(count) + " > 65535 truncated");
    }
    ++invNext;
  };
  for (const auto& e : inv) pushInventory(e.first, e.second);
  out->header.invCount = static_cast<uint32_t>(invNext);
  if (invDropped > 0) {
    AddWarning(warnings, "inventory capacity 128 exceeded: " + std::to_string(invDropped) +
                             " entries dropped");
  }

  // ---- 队伍 ----
  const size_t kept = party.size() < kPartyCount ? party.size() : kPartyCount;
  for (size_t i = 0; i < kept; ++i) {
    const int id = party[i];
    if (id < 0) continue;  // 0 可能是合法角色 id；只有负数才是空槽
    if (id > 0xFFFF) AddWarning(warnings, "party id " + std::to_string(id) + " > 65535 truncated");
    out->party[i].charId = static_cast<uint16_t>(id > 0xFFFF ? 0xFFFF : id);
    out->party[i].inParty = 1;
    if (i == 0) out->mapState.leaderId = out->party[i].charId;
  }
  out->header.partyCount = static_cast<uint32_t>(kept);
  if (party.size() > kPartyCount) {
    AddWarning(warnings, "v4 party has " + std::to_string(party.size()) + " ids; v6 has " +
                             std::to_string(kPartyCount) + " slots, " +
                             std::to_string(party.size() - kPartyCount) + " dropped");
  }

  AddWarning(warnings,
             "v4 has no money/playtime/thumbnail/sceneName/party stats/ghost data/NPC table/"
             "music/clock; those v6 fields are zero or empty");
  return true;
}

}  // namespace save
}  // namespace xyj
