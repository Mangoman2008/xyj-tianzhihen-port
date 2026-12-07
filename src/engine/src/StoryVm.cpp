// StoryVm.cpp -- see StoryVm.h
#include "StoryVm.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>

namespace {

constexpr std::size_t kBodyBias = 0x200;
constexpr std::size_t kFlagBytes = 1024;
constexpr int kFlagCount = 8192;
constexpr int kVarCount = 64;
constexpr int kMaxCallDepth = 64;
constexpr std::size_t kMaxStepsPerCall = 1000000;
// 同一个 pc 最多重复执行多少次才判死循环。合法脚本会用「设旗标→跳回→
// 查旗标」轮询，也不能因为玩家反复开菜单就报错；1024 次远大于剧本实际循环。
constexpr int kMaxRevisits = 1024;

inline uint16_t Read16(const uint8_t* b, std::size_t p) {
  return static_cast<uint16_t>(b[p] | (static_cast<uint16_t>(b[p + 1]) << 8));
}

inline uint32_t Read32(const uint8_t* b, std::size_t p) {
  return static_cast<uint32_t>(b[p]) |
         (static_cast<uint32_t>(b[p + 1]) << 8) |
         (static_cast<uint32_t>(b[p + 2]) << 16) |
         (static_cast<uint32_t>(b[p + 3]) << 24);
}

inline int16_t ReadS16(const uint8_t* b, std::size_t p) {
  return static_cast<int16_t>(Read16(b, p));
}

bool IsTerminator(uint16_t word) {
  return word == 0x0000 || word == 0xFFFF || word == 0xFF00 ||
         word == 0x3FFF || (word & 0x3FFF) == 0x3FFF;
}

bool IsTextOp(uint16_t op) {
  switch (op) {
    case 0x01:
    case 0x02:
    case 0x03:
    case 0x04:
    case 0x05:
    case 0x06:
    case 0x59:
    case 0x5A:
    case 0x7D:
    case 0xAB:
    case 0xAD:
      return true;
    default:
      return false;
  }
}

std::size_t TextHeader(uint16_t op) {
  switch (op) {
    case 0x01:
    case 0x02:
      return 6;
    case 0x03:
    case 0x04:
    case 0x05:
    case 0x06:
      return 14;
    case 0x59:
    case 0x5A:
      return 10;
    default:
      return 2;
  }
}

// 定长表：和 vm_ref.py 的 FIXED_LEN 逐项一致。
const std::array<int16_t, 0x4000>& FixedTable() {
  static const std::array<int16_t, 0x4000> table = [] {
    std::array<int16_t, 0x4000> a{};
    a.fill(-1);
    auto set = [&a](int op, int len) { a[static_cast<std::size_t>(op)] = static_cast<int16_t>(len); };
    set(0x07, 2); set(0x08, 4); set(0x09, 2); set(0x0A, 6); set(0x0B, 6);
    set(0x0C, 8); set(0x0D, 4); set(0x0E, 4); set(0x0F, 6); set(0x10, 8);
    set(0x11, 8); set(0x12, 4); set(0x13, 2); set(0x15, 8); set(0x16, 8);
    set(0x19, 4); set(0x1A, 4); set(0x1B, 14); set(0x1C, 6); set(0x1D, 6);
    set(0x1E, 6); set(0x1F, 6); set(0x20, 10); set(0x21, 10); set(0x22, 4);
    set(0x23, 8); set(0x24, 8); set(0x25, 2); set(0x26, 4); set(0x27, 4);
    set(0x28, 8); set(0x2A, 2); set(0x2B, 2); set(0x2C, 6); set(0x2D, 6);
    set(0x2E, 4); set(0x2F, 4); set(0x30, 4); set(0x31, 4); set(0x32, 10);
    set(0x33, 2); set(0x34, 16); set(0x35, 2); set(0x36, 6); set(0x37, 4);
    set(0x38, 4); set(0x39, 4); set(0x3A, 10); set(0x3B, 4); set(0x3C, 2);
    set(0x3D, 2); set(0x3E, 18); set(0x40, 2); set(0x41, 4); set(0x42, 16);
    set(0x43, 4); set(0x44, 4); set(0x45, 4); set(0x46, 10); set(0x47, 6);
    set(0x48, 4); set(0x49, 8); set(0x4A, 2); set(0x4B, 4); set(0x4C, 6);
    set(0x4D, 6); set(0x4E, 4); set(0x4F, 16); set(0x50, 2); set(0x51, 10);
    set(0x52, 6); set(0x53, 16); set(0x54, 6); set(0x55, 10); set(0x56, 10);
    set(0x58, 4); set(0x5B, 4); set(0x5C, 4); set(0x5D, 4); set(0x5E, 2);
    set(0x5F, 2); set(0x61, 2); set(0x62, 4); set(0x63, 4); set(0x64, 6);
    set(0x65, 4); set(0x66, 6); set(0x67, 6); set(0x68, 6); set(0x69, 2);
    set(0x6A, 4); set(0x6B, 6); set(0x6C, 6); set(0x6E, 6); set(0x6F, 6);
    set(0x70, 2); set(0x71, 6); set(0x72, 8); set(0x73, 4); set(0x75, 6);
    set(0x76, 4); set(0x77, 4); set(0x78, 10); set(0x79, 2); set(0x7A, 2);
    set(0x7B, 10); set(0x7C, 2); set(0x7E, 10); set(0x7F, 10); set(0x80, 6);
    set(0x81, 8); set(0x82, 8); set(0x83, 6); set(0x84, 8); set(0x86, 10);
    set(0x87, 2); set(0x88, 6); set(0x89, 2); set(0x8A, 14); set(0x8B, 4);
    set(0x8C, 6); set(0x8D, 6); set(0x8E, 8); set(0x8F, 2); set(0x90, 4);
    set(0x91, 6); set(0x92, 6); set(0x93, 2); set(0x94, 2); set(0x95, 2);
    set(0x96, 6); set(0x97, 10); set(0x98, 2); set(0x99, 10); set(0x9A, 4);
    set(0x9B, 2); set(0x9C, 2); set(0x9D, 8); set(0x9E, 2); set(0x9F, 2);
    set(0xA0, 2); set(0xA1, 4); set(0xA2, 4); set(0xA3, 8); set(0xA4, 8);
    set(0xA5, 10); set(0xA6, 10); set(0xA7, 8); set(0xA8, 8); set(0xAA, 2);
    set(0xAC, 2); set(0xAE, 6); set(0xAF, 2); set(0xB0, 2); set(0xB1, 2);
    set(0xB2, 4); set(0xB3, 10); set(0xB4, 2); set(0xB5, 8); set(0xB6, 8);
    set(0xB7, 8); set(0xB8, 12); set(0xB9, 12); set(0xBA, 10); set(0xBB, 10);
    set(0xBC, 6); set(0xBD, 6); set(0xBE, 6); set(0xBF, 4); set(0xC0, 2);
    set(0xC1, 12); set(0xC2, 8); set(0xC3, 8); set(0xC4, 2); set(0xC5, 8);
    set(0xC6, 8); set(0xC7, 8); set(0xC8, 12); set(0xC9, 12); set(0xCA, 12);
    set(0xCC, 12); set(0xCD, 2); set(0xCE, 4); set(0xCF, 6); set(0xD0, 6);
    set(0xD1, 4); set(0xD2, 2); set(0xD3, 2); set(0xD4, 2); set(0xD5, 14);
    set(0xD6, 2);
    set(0x3FFF, 2); set(0x0402, 2); set(0x0401, 2);
    return a;
  }();
  return table;
}

bool FindTextEnd(const uint8_t* b, std::size_t len, std::size_t start, std::size_t* q) {
  for (std::size_t i = start; i + 1 < len; ++i) {
    if (b[i] == 0x25 && b[i + 1] == 0x51) {  // "%Q"
      *q = i;
      return true;
    }
  }
  return false;
}

std::string Basename(const std::string& path) {
  const std::size_t p = path.find_last_of("/\\");
  return p == std::string::npos ? path : path.substr(p + 1);
}

std::string Dirname(const std::string& path) {
  const std::size_t p = path.find_last_of("/\\");
  return p == std::string::npos ? std::string(".") : path.substr(0, p);
}

bool FileExists(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return f.good();
}

}  // namespace

StoryVm::StoryVm() {
  std::memset(flags_, 0, sizeof(flags_));
  std::memset(vars_, 0, sizeof(vars_));
  randomState_ = 0x2545F491u;
}

StoryVm::~StoryVm() = default;

bool StoryVm::LoadOne(int fileIdx, const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
  if (raw.size() < kBodyBias + 8) return false;

  TalkFile tf;
  tf.body.assign(raw.begin() + static_cast<std::ptrdiff_t>(kBodyBias), raw.end());
  const uint32_t first = Read32(tf.body.data(), 4);
  if (first < 8) return false;
  const std::size_t n = (static_cast<std::size_t>(first) - 4) / 4;
  if (n == 0 || n > 2000) return false;
  tf.offsets.resize(n + 1);
  for (std::size_t i = 0; i <= n; ++i) {
    if (4 * i + 4 > tf.body.size()) return false;
    tf.offsets[i] = Read32(tf.body.data(), 4 * i);
  }
  // slot1..slotn 必须指向 0x0402；slot0 是哨兵/保留。
  for (std::size_t slot = 1; slot <= n; ++slot) {
    const std::size_t off = tf.offsets[slot];
    if (off + 2 > tf.body.size()) return false;
    if (Read16(tf.body.data(), off) != 0x0402) return false;
  }
  files_[fileIdx] = std::move(tf);
  return true;
}

bool StoryVm::LoadAll(const std::string& dir) {
  files_.clear();
  dir_ = dir;
  bool any = false;
  for (int i = 1; i <= 4; ++i) {
    const std::string path = dir + "/talk" + std::to_string(i) + ".dat";
    if (!FileExists(path)) continue;
    if (LoadOne(i, path)) any = true;
  }
  return any;
}

bool StoryVm::Load(const std::string& datPath) {
  const std::string base = Basename(datPath);
  int idx = 0;
  if (std::sscanf(base.c_str(), "talk%d.dat", &idx) != 1 || idx < 1 || idx > 4) {
    return false;
  }
  files_.clear();
  dir_ = Dirname(datPath);
  if (!LoadOne(idx, datPath)) return false;
  // A1 跨文件尾调用：把同目录的其它 talk 文件也带上。
  for (int i = 1; i <= 4; ++i) {
    if (i == idx) continue;
    const std::string path = dir_ + "/talk" + std::to_string(i) + ".dat";
    if (FileExists(path)) LoadOne(i, path);
  }
  return true;
}

bool StoryVm::LoadScript(int scriptId, const std::vector<uint8_t>& body) {
  if (scriptId < 0 || body.size() < 2) return false;
  testScripts_[scriptId] = body;
  return true;
}

void StoryVm::Reset() {
  std::memset(flags_, 0, sizeof(flags_));
  std::memset(vars_, 0, sizeof(vars_));
  items_.clear();
  roles_.clear();
  roleVarWords_.clear();
  roleTalkScript_.clear();
  dialog_ = DialogState{};
  movieFrame_ = 0;
  choice_ = 0;
  scene_ = 0;
  speaker_ = -1;
  active_ = false;
  currentScriptId_ = -1;
  currentFileIdx_ = -1;
  code_ = nullptr;
  codeSize_ = 0;
  pc_ = 0;
  visits_.clear();
  callDepth_ = 0;
  stats_ = Stats{};
}

StoryVm::Ref StoryVm::Resolve(int scriptId) const {
  Ref r;
  if (scriptId < 0) return r;

  auto t = testScripts_.find(scriptId);
  if (t != testScripts_.end()) {
    r.ok = true;
    r.fileIdx = -1;
    r.scriptId = scriptId;
    r.code = t->second.data();
    r.size = t->second.size();
    r.pc = 0;
    return r;
  }

  const int fileIdx = scriptId / 2000 + 1;
  const int slot = scriptId % 2000;
  auto fit = files_.find(fileIdx);
  if (fit == files_.end()) return r;
  const TalkFile& tf = fit->second;
  if (slot < 1 || static_cast<std::size_t>(slot) >= tf.offsets.size()) return r;
  const std::size_t off = tf.offsets[static_cast<std::size_t>(slot)];
  if (off + 2 > tf.body.size()) return r;
  if (Read16(tf.body.data(), off) != 0x0402) return r;
  r.ok = true;
  r.fileIdx = fileIdx;
  r.scriptId = scriptId;
  r.code = tf.body.data();
  r.size = tf.body.size();
  r.pc = off;
  return r;
}

std::vector<int> StoryVm::ScriptIds() const {
  std::vector<int> out;
  for (const auto& kv : files_) {
    const int fileIdx = kv.first;
    const TalkFile& tf = kv.second;
    for (std::size_t slot = 1; slot < tf.offsets.size(); ++slot) {
      const std::size_t off = tf.offsets[slot];
      if (off + 2 <= tf.body.size() && Read16(tf.body.data(), off) == 0x0402) {
        out.push_back((fileIdx - 1) * 2000 + static_cast<int>(slot));
      }
    }
  }
  for (const auto& kv : testScripts_) out.push_back(kv.first);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool StoryVm::ValidateTarget(std::size_t target, std::size_t len) const {
  return target + 2 <= len;
}

void StoryVm::Fail(Event* ev, const std::string& why, int pc, int op) {
  active_ = false;
  ev->kind = EventKind::Error;
  ev->scriptId = currentScriptId_;
  ev->pc = pc;
  ev->op = op;
  ev->detail = why;
}

StoryVm::Event StoryVm::Start(int scriptId) {
  Event ev;
  const Ref r = Resolve(scriptId);
  if (!r.ok) {
    ev.kind = EventKind::Error;
    ev.scriptId = scriptId;
    ev.detail = "script id not found";
    active_ = false;
    return ev;
  }
  active_ = true;
  currentScriptId_ = scriptId;
  currentFileIdx_ = r.fileIdx;
  code_ = r.code;
  codeSize_ = r.size;
  pc_ = r.pc;
  visits_.clear();
  jumpLog_.clear();
  callDepth_ = 0;
  speaker_ = -1;
  ev.kind = EventKind::None;
  ev.scriptId = scriptId;
  ev.pc = static_cast<int>(pc_);
  return ev;
}

StoryVm::Event StoryVm::Step(int scriptId) {
  if (!active_ || currentScriptId_ != scriptId) {
    // Start() 成功时按约定返回 EventKind::None（表示"已就绪、还没执行"）。
    // 调用方的事件泵通常把 None 当成"脚本结束"，如果直接 return Start(...)，
    // 第一条指令永远不会执行：Step(100) 只会返回一个 None，引擎随即 break。
    // 因此这里 Start 成功后要继续执行一步，把真正的第一个事件交出去；
    // Start 失败（Error）才原样返回。
    const Event start = Start(scriptId);
    if (start.kind != EventKind::None) return start;
  }
  return Step();
}

bool StoryVm::Decode(const uint8_t* b, std::size_t len, std::size_t pc, Insn* out) const {
  if (pc + 2 > len) return false;
  const uint16_t word = Read16(b, pc);
  const uint16_t op = static_cast<uint16_t>(word & 0x3FFF);
  out->op = op;
  out->ptrs.clear();
  out->hasText = false;
  out->textStart = 0;
  out->textEnd = 0;

  if (op == 0x0402) {
    out->size = 2;
    return true;
  }

  if (IsTextOp(op)) {
    std::size_t q = 0;
    if (!FindTextEnd(b, len, pc + 2, &q)) return false;
    const std::size_t hl = TextHeader(op);
    if (pc + hl > q) return false;
    out->size = q + 2 - pc;
    out->hasText = true;
    out->textStart = pc + hl;
    out->textEnd = q;
    return true;
  }

  if (op == 0x60 || op == 0xC2) {
    std::size_t q = 0;
    if (!FindTextEnd(b, len, pc + 2, &q)) return false;
    out->size = q + 2 - pc;
    out->hasText = true;
    out->textStart = pc + 2;
    out->textEnd = q;
    return true;
  }

  if (op == 0x14 || op == 0xA9) {
    if (pc + 4 > len) return false;
    const std::size_t n = static_cast<std::size_t>(Read16(b, pc + 2) & 0x3FFF);
    const std::size_t item = (op == 0x14) ? 6 : 12;
    if (n > (len - pc) / item) return false;
    out->size = 4 + n * item;
    out->ptrs.push_back(2);
    return true;
  }

  if (op == 0x17 || op == 0x18) {
    std::size_t p = pc + 2;
    while (p + 1 < len && Read16(b, p) != 0xFF00) p += 2;
    if (p + 1 >= len) return false;
    if (p + 2 + 4 > len) return false;
    out->size = p + 2 + 4 - pc;
    out->ptrs.push_back(static_cast<uint32_t>((p + 2) - pc));
    return true;
  }

  if (op == 0x3F) {
    std::size_t p = pc + 4;
    if (p > len) return false;
    while (p + 1 < len && Read16(b, p) != 0xFF00) p += 2;
    if (p + 1 >= len) return false;
    out->size = p + 2 - pc;
    return true;
  }

  if (op == 0x6D) {
    if (pc + 4 > len) return false;
    out->size = (static_cast<std::size_t>(Read16(b, pc + 2)) + 2) * 2;
    return out->size <= len - pc;
  }

  if (op == 0x74) {
    if (pc + 4 > len) return false;
    out->size = static_cast<std::size_t>(Read16(b, pc + 2)) * 6 + 4;
    return out->size <= len - pc;
  }

  if (op == 0x85) {
    std::size_t p = pc + 2;
    while (p + 1 < len && Read16(b, p) != 0x0000) p += 2;
    if (p + 1 >= len) return false;
    out->size = p + 2 - pc;
    return true;
  }

  if (op == 0x29 || op == 0x57 || op == 0xCB) {
    std::size_t p = pc + ((op == 0xCB) ? 6 : 2);
    if (p > len) return false;
    bool terminated = false;
    while (p + 3 < len) {
      const uint32_t v = Read32(b, p);
      if (v == 0xFF00FF00u || (v & 0xFFFFu) == 0xFF00u) {
        if (v == 0xFF00FF00u) p += 4;
        terminated = true;
        break;
      }
      out->ptrs.push_back(static_cast<uint32_t>(p - pc));
      p += 4;
    }
    if (!terminated) return false;
    out->size = p - pc;
    return out->size <= len - pc;
  }

  const int fixed = FixedTable()[op];
  if (fixed < 0) return false;
  out->size = static_cast<std::size_t>(fixed);
  return out->size <= len - pc;
}

StoryVm::Event StoryVm::Step() {
  Event ev;
  ev.scriptId = currentScriptId_;
  if (!active_) {
    ev.kind = EventKind::Error;
    ev.detail = "not running";
    return ev;
  }

  std::size_t guard = 0;
  while (true) {
    if (++guard > kMaxStepsPerCall) {
      stats_.loopErrors++;
      Fail(&ev, "step guard exceeded (possible infinite loop)", static_cast<int>(pc_), -1);
      return ev;
    }
    if (pc_ + 2 > codeSize_) {
      stats_.badTargets++;
      Fail(&ev, "pc out of range", static_cast<int>(pc_), -1);
      return ev;
    }

    const uint64_t key =
        (static_cast<uint64_t>(static_cast<uint32_t>(currentFileIdx_ + 2)) << 32) |
        static_cast<uint64_t>(pc_);
    const int seen = ++visits_[key];
    if (seen > kMaxRevisits) {
      stats_.loopErrors++;
      Fail(&ev, "loop: pc revisited too often", static_cast<int>(pc_), -1);
      return ev;
    }

    const uint16_t word = Read16(code_, pc_);
    if (IsTerminator(word)) {
      active_ = false;
      ev.kind = EventKind::End;
      ev.pc = static_cast<int>(pc_);
      ev.op = static_cast<int>(word & 0x3FFF);
      return ev;
    }

    Insn ins;
    if (!Decode(code_, codeSize_, pc_, &ins)) {
      stats_.decodeErrors++;
      stats_.unknownOpcodes++;
      Fail(&ev, "decode failed", static_cast<int>(pc_), static_cast<int>(word & 0x3FFF));
      return ev;
    }

    stats_.instructions++;
    const std::size_t nxt = pc_ + ins.size;
    const uint16_t op = ins.op;
    ++stats_.opHits[op];

    // ---------------- 控制流 ----------------
    if (op == 0x0F) {
      if (pc_ + 6 > codeSize_) {
        stats_.badTargets++;
        Fail(&ev, "GOTO operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const std::size_t target = Read32(code_, pc_ + 2);
      if (!ValidateTarget(target, codeSize_)) {
        stats_.badTargets++;
        Fail(&ev, "GOTO target out of range", static_cast<int>(pc_), op);
        return ev;
      }
      pc_ = target;
      continue;
    }

    if (op == 0x15 || op == 0x16) {
      if (pc_ + 8 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_FLAG operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int fid = Read16(code_, pc_ + 2);
      const std::size_t target = Read32(code_, pc_ + 4);
      const bool set = Flag(fid);
      const bool take = (op == 0x15) ? set : !set;
      if (take) {
        if (!ValidateTarget(target, codeSize_)) {
          stats_.badTargets++;
          Fail(&ev, "IF_FLAG target out of range", static_cast<int>(pc_), op);
          return ev;
        }
        pc_ = target;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    if (op == 0x17 || op == 0x18) {
      std::size_t p = pc_ + 2;
      std::vector<int> ids;
      while (p + 1 < codeSize_ && Read16(code_, p) != 0xFF00) {
        ids.push_back(Read16(code_, p));
        p += 2;
      }
      if (p + 1 + 4 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "flag list truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const std::size_t target = Read32(code_, p + 2);
      bool take = (op == 0x17) ? true : false;
      if (op == 0x17) {
        for (int id : ids) {
          if (!Flag(id)) { take = false; break; }
        }
      } else {
        for (int id : ids) {
          if (Flag(id)) { take = true; break; }
        }
      }
      if (take) {
        if (!ValidateTarget(target, codeSize_)) {
          stats_.badTargets++;
          Fail(&ev, "flag list target out of range", static_cast<int>(pc_), op);
          return ev;
        }
        pc_ = target;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    if (op == 0x20 || op == 0x21) {
      if (pc_ + 10 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_VAR operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int vid = Read16(code_, pc_ + 2);
      const int val = ReadS16(code_, pc_ + 4);
      const std::size_t target = Read32(code_, pc_ + 6);
      // 原版按 u32 比较（0x0042F8BC jb / 0x0042F8EF ja），负值按 0xFFFFFFFF 参与。
      const uint32_t v = static_cast<uint32_t>(Var(vid));
      const uint32_t limit = static_cast<uint32_t>(val);
      const bool take = (op == 0x20) ? (v >= limit) : (v <= limit);
      if (take) {
        if (!ValidateTarget(target, codeSize_)) {
          stats_.badTargets++;
          Fail(&ev, "IF_VAR target out of range", static_cast<int>(pc_), op);
          return ev;
        }
        pc_ = target;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    // ---------------- P0-A 跳转类 ----------------
    // 0x29 JumpByChoice：[op, u32 target... 0xFF00FF00]；用 SetChoice() 做下标。
    // 证据：talk1..4 共 68 条，195 个 u32 目标全部落在合法指令边界上
    // （见 evidence_ops.json）。目标值必须从表项里读，不能拿表项位置当目标。
    if (op == 0x29) {
      stats_.jumpChoices++;
      const std::size_t count = ins.ptrs.size();
      if (count == 0) {
        pc_ = nxt;
        continue;
      }
      int choice = choiceSource_ ? choiceSource_(static_cast<int>(count)) : choice_;
      choice_ = 0;  // 原版跳完就清 0
      if (choice < 0 || static_cast<std::size_t>(choice) >= count) {
        choice = 0;  // 原版越界报错后按 0 走
      }
      const std::size_t target = Read32(code_, pc_ + ins.ptrs[static_cast<std::size_t>(choice)]);
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), -1, -1, -1,
                 choice, static_cast<int>(count), true);
      if (!JumpTo(&ev, target, "JumpByChoice", static_cast<int>(pc_), op)) return ev;
      continue;
    }

    // 0x57 RandomJump：[op, u32 target... 0xFF00FF00]；由 SetRandomSource 注入。
    if (op == 0x57) {
      stats_.jumpRandoms++;
      const std::size_t count = ins.ptrs.size();
      if (count == 0) {
        pc_ = nxt;
        continue;
      }
      const int pick = NextRandom(static_cast<int>(count));
      const std::size_t target = Read32(code_, pc_ + ins.ptrs[static_cast<std::size_t>(pick)]);
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), -1, -1, -1,
                 pick, static_cast<int>(count), true);
      if (!JumpTo(&ev, target, "RandomJump", static_cast<int>(pc_), op)) return ev;
      continue;
    }

    // 0xCB SwitchRoleVariable：[op, role(u16), var(u16), u32 target... 0xFF00FF00]
    // 下标 = 角色变量值；越界按「不跳」处理（原版报错并跳过表）。
    if (op == 0xCB) {
      stats_.jumpRoleSwitch++;
      const int role = Read16(code_, pc_ + 2);
      const int var = Read16(code_, pc_ + 4);
      const int value = RoleVar(role, var);
      const std::size_t count = ins.ptrs.size();
      const bool take = (value >= 0 && static_cast<std::size_t>(value) < count);
      const std::size_t target = take ? Read32(code_, pc_ + ins.ptrs[static_cast<std::size_t>(value)]) : 0;
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), role, -1, var,
                 value, static_cast<int>(count), take);
      if (!take) {
        // 原版 Advance 的字节数是「表头 + 目标表」，不含 0xFF00FF00 结束标记，
        // 也就是越界后正好落在结束标记上 -> 下一条是 End。我们的 nxt 会跳过
        // 结束标记，所以这里退回到表尾。
        pc_ = pc_ + 6 + 4 * count;
        continue;
      }
      if (!JumpTo(&ev, target, "SwitchRoleVariable", static_cast<int>(pc_), op)) return ev;
      continue;
    }

    // 0x7E / 0x7F JumpIfAction(Not)：[op, role, action, u32 target]
    // 角色 action 来自 RoleState（引擎注入），未知角色不匹配。
    if (op == 0x7E || op == 0x7F) {
      if (pc_ + 10 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_ACTION operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.jumpActions++;
      const int role = Read16(code_, pc_ + 2);
      const int action = Read16(code_, pc_ + 4);
      const std::size_t target = Read32(code_, pc_ + 6);
      const bool match = (RoleStateOf(role).action == action);
      const bool take = (op == 0x7E) ? match : !match;
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), role, -1, -1,
                 action, 0, take);
      if (take) {
        if (!JumpTo(&ev, target, "JumpIfAction", static_cast<int>(pc_), op)) return ev;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    // 0xCC JumpIfRolesApart：[op, role1, role2, tiles(u16), u32 target]
    // 原版欧氏距离取整后 > TileSize*tiles 才跳。
    if (op == 0xCC) {
      if (pc_ + 12 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "ROLES_APART operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.jumpRolesApart++;
      const int role1 = Read16(code_, pc_ + 2);
      const int role2 = Read16(code_, pc_ + 4);
      const int tiles = Read16(code_, pc_ + 6);
      const std::size_t target = Read32(code_, pc_ + 8);
      auto it1 = roles_.find(role1);
      auto it2 = roles_.find(role2);
      bool take = false;
      if (!(it1 == roles_.end() || it2 == roles_.end() ||
            !it1->second.present || !it2->second.present)) {
        const int64_t dx = static_cast<int64_t>(it1->second.x) - it2->second.x;
        const int64_t dy = static_cast<int64_t>(it1->second.y) - it2->second.y;
        const int64_t sq = dx * dx + dy * dy;
        const int64_t limit = (static_cast<int64_t>(tiles) + 1) * tileSize_;
        take = (sq >= limit * limit);
      }
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), role1, role2, -1,
                 0, tiles, take);
      if (take) {
        if (!JumpTo(&ev, target, "JumpIfRolesApart", static_cast<int>(pc_), op)) return ev;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    if (op == 0xA3 || op == 0xA4) {
      if (pc_ + 8 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_SCENE operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int city = Read16(code_, pc_ + 2);
      const std::size_t target = Read32(code_, pc_ + 4);
      const bool take = (op == 0xA3) ? (scene_ != city) : (scene_ == city);
      if (take) {
        if (!ValidateTarget(target, codeSize_)) {
          stats_.badTargets++;
          Fail(&ev, "IF_SCENE target out of range", static_cast<int>(pc_), op);
          return ev;
        }
        pc_ = target;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    if (op == 0xA5 || op == 0xA6) {
      if (pc_ + 10 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_ITEM operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int item = Read16(code_, pc_ + 2);
      const int cnt = Read16(code_, pc_ + 4);
      const std::size_t target = Read32(code_, pc_ + 6);
      const int have = Item(item);
      const bool take = (op == 0xA5) ? (have >= cnt) : (have <= cnt);
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), -1, -1, -1,
                 item, cnt, take);
      if (take) {
        if (!ValidateTarget(target, codeSize_)) {
          stats_.badTargets++;
          Fail(&ev, "IF_ITEM target out of range", static_cast<int>(pc_), op);
          return ev;
        }
        pc_ = target;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    // 0x81 / 0x82 JumpIfItem(JumpIfNoItem)：[op, item(u16), u32 target]
    // 语义证据：0x80 的 398 条里道具 id 落在 3001..3258；0x81/0x82 的 12 条
    // 目标同样全部落在指令边界。判定用 VM 道具镜像（0x80 写入 / SetItem 注入）。
    if (op == 0x81 || op == 0x82) {
      if (pc_ + 8 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_ITEM_FLAG operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.itemJumps++;
      const int item = Read16(code_, pc_ + 2);
      const std::size_t target = Read32(code_, pc_ + 4);
      const bool have = Item(item) > 0;
      const bool take = (op == 0x81) ? have : !have;
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), -1, -1, -1,
                 item, 0, take);
      if (take) {
        if (!JumpTo(&ev, target, "JumpIfItem", static_cast<int>(pc_), op)) return ev;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    // 0xC5 / 0xC6 / 0xC7 角色变量写：写/加/减。
    if (op == 0xC5 || op == 0xC6 || op == 0xC7) {
      if (pc_ + 8 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "ROLE_VAR operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int role = Read16(code_, pc_ + 2);
      const int var = Read16(code_, pc_ + 4);
      const int value = Read16(code_, pc_ + 6);
      bool ok = false;
      if (op == 0xC5) ok = SetRoleVar(role, var, value);
      else if (op == 0xC6) ok = AddRoleVar(role, var, value);
      else ok = SubRoleVar(role, var, value);
      if (!ok) {
        // 变量只定义 1/2；原版对未知变量不写也不报错，这里保持前进。
      } else {
        stats_.roleVarWrites++;
      }
      pc_ = nxt;
      continue;
    }

    // 0xC8 / 0xC9 / 0xCA 角色变量条件跳：>= / <= / ==（无符号比较）。
    if (op == 0xC8 || op == 0xC9 || op == 0xCA) {
      if (pc_ + 12 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "JUMP_ROLE_VAR operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.jumpRoleVars++;
      const int role = Read16(code_, pc_ + 2);
      const int var = Read16(code_, pc_ + 4);
      const uint32_t limit = Read16(code_, pc_ + 6);
      const std::size_t target = Read32(code_, pc_ + 8);
      const uint32_t value = static_cast<uint32_t>(RoleVar(role, var));
      bool take = false;
      if (op == 0xC8) take = value >= limit;
      else if (op == 0xC9) take = value <= limit;
      else take = value == limit;
      RecordJump(op, static_cast<int>(pc_), static_cast<int>(target), role, -1, var,
                 static_cast<int>(value), static_cast<int>(limit), take);
      if (take) {
        if (!JumpTo(&ev, target, "JumpIfRoleVariable", static_cast<int>(pc_), op)) return ev;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    if (op == 0x10 || op == 0x11) {
      if (pc_ + 8 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "IF_ROLE operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int role = Read16(code_, pc_ + 2);
      const std::size_t target = Read32(code_, pc_ + 4);
      // 原版语义：0x10 = 移动空闲（没有该角色的脚本走位记录）时跳，
      // 0x11 = 移动中时跳。旧实现误当「角色在场/不在场」。
      auto it = roles_.find(role);
      const bool known = (it != roles_.end());
      const bool moving = known && it->second.moving;
      const bool take = (op == 0x10) ? (known && !moving) : (known && moving);
      if (take) {
        if (!JumpTo(&ev, target, "JumpIfMove", static_cast<int>(pc_), op)) return ev;
      } else {
        pc_ = nxt;
      }
      continue;
    }

    // ---------------- 状态写入 ----------------
    if (op == 0x19) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "SET_FLAG truncated", static_cast<int>(pc_), op); return ev; }
      SetFlag(Read16(code_, pc_ + 2), true);
      stats_.setFlags++;
      pc_ = nxt;
      continue;
    }
    if (op == 0x1A) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "CLEAR_FLAG truncated", static_cast<int>(pc_), op); return ev; }
      SetFlag(Read16(code_, pc_ + 2), false);
      stats_.clearFlags++;
      pc_ = nxt;
      continue;
    }
    if (op == 0x1D) {
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "VAR_SET truncated", static_cast<int>(pc_), op); return ev; }
      SetVar(Read16(code_, pc_ + 2), ReadS16(code_, pc_ + 4));
      pc_ = nxt;
      continue;
    }
    if (op == 0x1E) {
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "VAR_ADD truncated", static_cast<int>(pc_), op); return ev; }
      AddVar(Read16(code_, pc_ + 2), ReadS16(code_, pc_ + 4));
      pc_ = nxt;
      continue;
    }
    if (op == 0x1F) {
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "VAR_SUB truncated", static_cast<int>(pc_), op); return ev; }
      SubVar(Read16(code_, pc_ + 2), ReadS16(code_, pc_ + 4));
      pc_ = nxt;
      continue;
    }
    if (op == 0x5B) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "SET_SPEAKER truncated", static_cast<int>(pc_), op); return ev; }
      speaker_ = Read16(code_, pc_ + 2);
      pc_ = nxt;
      continue;
    }

    // ---------------- 对话窗口状态（第二批） ----------------
    // 证据：talk1..4 的十六进制样本（06 节 ops 表）+ 原版 Run*Command 的
    // case 体读取顺序；这些命令只改下一窗的显示/等待选项，不改变控制流。
    if (op == 0x07) {  // DialogNoSkip
      dialog_.noSkip = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x08) {  // DialogTimeout：1/10 秒
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "DIALOG_TIMEOUT truncated", static_cast<int>(pc_), op); return ev; }
      dialog_.timed = true;
      dialog_.timeout = Read16(code_, pc_ + 2);
      pc_ = nxt;
      continue;
    }
    if (op == 0x09) {  // DialogNoAdvance
      dialog_.noAdvance = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x50) {  // DialogOverlay
      dialog_.overlay = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x69) {  // DialogSingleLine
      dialog_.singleLine = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x79) {  // DialogBubble
      dialog_.bubble = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x7A) {  // StopSkipping
      dialog_.skipAll = false;
      pc_ = nxt;
      continue;
    }
    if (op == 0xA0) {  // DialogCentred
      dialog_.centred = true;
      pc_ = nxt;
      continue;
    }
    if (op == 0x76 || op == 0x77 || op == 0x8B) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "DIALOG_WAIT truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.actor = role;
      if (op == 0x76) {
        stats_.dialogCloses++;
        ev.kind = EventKind::CloseDialog;
      } else {
        stats_.waits++;
        ev.kind = EventKind::WaitDialog;
      }
      pc_ = nxt;
      return ev;
    }

    // ---------------- 角色状态（第二批） ----------------
    // 0x0A/0x0B/0x2D 写 act/action/direction；0x28 放格子；0x26/0x27 显隐；
    // 0x12 标走位中。0x7E/0x7F/0xCC 直接读这些字段。
    if (op == 0x0A || op == 0x0B || op == 0x2D) {
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "ROLE_ACT truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      const int value = Read16(code_, pc_ + 4);
      RoleState st = RoleStateOf(role);
      if (op == 0x0A) st.action = value;
      else if (op == 0x0B) st.direction = value;
      else st.act = value;
      roles_[role] = st;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }
    // 0x28 PutRole：[role, col, row]（0x0C PutRoleOnTile 本作 0 样本，不猜）。
    if (op == 0x28) {
      if (pc_ + 8 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "PUT_ROLE truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      RoleState st = RoleStateOf(role);
      st.x = Read16(code_, pc_ + 4);
      st.y = Read16(code_, pc_ + 6);
      st.present = true;
      roles_[role] = st;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }
    // 0x12 ResumeMove：[role]（0x0D StepRole 本作 0 样本，不猜）。
    if (op == 0x12) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "ROLE_MOVE truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      RoleState st = RoleStateOf(role);
      st.moving = true;
      roles_[role] = st;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }
    if (op == 0x26 || op == 0x27 || op == 0x2A || op == 0x2B) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "ROLE_FLAG truncated", static_cast<int>(pc_), op); return ev; }
      if (op == 0x2A) {
        dialog_.inputLocked = true;
        pc_ = nxt;
        continue;
      }
      if (op == 0x2B) {
        dialog_.inputLocked = false;
        pc_ = nxt;
        continue;
      }
      const int role = Read16(code_, pc_ + 2);
      RoleState st = RoleStateOf(role);
      st.present = (op == 0x27);
      if (op == 0x26) st.moving = false;
      roles_[role] = st;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }
    if (op == 0x64) {  // SetEvent：角色 -> 事件脚本编号
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "SET_EVENT truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      const int script = Read16(code_, pc_ + 4);
      roleTalkScript_[role] = script;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }

    // ---------------- 等待（第二批） ----------------
    if (op == 0x43) {  // Wait：帧数
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "WAIT truncated", static_cast<int>(pc_), op); return ev; }
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x33 || op == 0x35 || op == 0x70) {  // WaitPan/WaitFade/WaitEffects
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      pc_ = nxt;
      return ev;
    }
    if (op == 0x6A) {  // WaitAnimationA：角色
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "WAIT_ANIM truncated", static_cast<int>(pc_), op); return ev; }
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.actor = Read16(code_, pc_ + 2);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x6B) {  // WaitActRounds：角色 + 回合
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "WAIT_ACT truncated", static_cast<int>(pc_), op); return ev; }
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.actor = Read16(code_, pc_ + 2);
      ev.value = Read16(code_, pc_ + 4);
      pc_ = nxt;
      return ev;
    }

    // ---------------- 头像 / 特效 / 地图动画 / 属性（第三批） ----------------
    if (op == 0x51) {  // HeadIn：[act, action, x(i16), place]
      if (pc_ + 10 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "HEAD_IN truncated", static_cast<int>(pc_), op); return ev; }
      stats_.portraits++;
      ev.kind = EventKind::Portrait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      ev.value2 = Read16(code_, pc_ + 4);
      ev.x = ReadS16(code_, pc_ + 6);
      ev.y = Read16(code_, pc_ + 8);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x52) {  // HeadOut：[act, action]
      if (pc_ + 6 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "HEAD_OUT truncated", static_cast<int>(pc_), op); return ev; }
      stats_.portraits++;
      ev.kind = EventKind::Portrait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      ev.value2 = Read16(code_, pc_ + 4);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x56) {  // ChangeHead：[oldAct, oldAction, newAct, newAction]
      if (pc_ + 10 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "CHANGE_HEAD truncated", static_cast<int>(pc_), op); return ev; }
      stats_.portraits++;
      ev.kind = EventKind::Portrait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      ev.value2 = Read16(code_, pc_ + 4);
      ev.act = Read16(code_, pc_ + 6);
      ev.action = Read16(code_, pc_ + 8);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x53 || op == 0x54) {  // LineEffect / LineEffectMode
      stats_.effects++;
      ev.kind = EventKind::Effect;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);  // mode
      if (op == 0x53 && pc_ + 16 <= codeSize_) {
        // [mode, color, lines, x, y, limit, count, 保留字]
        ev.value2 = Read16(code_, pc_ + 4);
        ev.marks = Read16(code_, pc_ + 6);
        ev.x = Read16(code_, pc_ + 8);
        ev.y = Read16(code_, pc_ + 10);
        ev.args[0] = Read16(code_, pc_ + 12);
        ev.args[1] = Read16(code_, pc_ + 14);
      }
      pc_ = nxt;
      return ev;
    }
    if (op == 0x78) {  // SetActData：[role, act, action, direction]，0xFFFF 保持
      if (pc_ + 10 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "SET_ACT_DATA truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      RoleState st = RoleStateOf(role);
      const int act = Read16(code_, pc_ + 4);
      const int action = Read16(code_, pc_ + 6);
      const int dir = Read16(code_, pc_ + 8);
      if (act != 0xFFFF) st.act = act;
      if (action != 0xFFFF) st.action = action;
      if (dir != 0xFFFF) st.direction = dir;
      roles_[role] = st;
      stats_.roleStateWrites++;
      pc_ = nxt;
      continue;
    }
    if (op == 0x86) {  // ChangeVitals：[role, hp, mp, tp]
      if (pc_ + 10 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "CHANGE_VITALS truncated", static_cast<int>(pc_), op); return ev; }
      const int role = Read16(code_, pc_ + 2);
      RoleState st = RoleStateOf(role);
      st.hp = Read16(code_, pc_ + 4);
      st.mp = Read16(code_, pc_ + 6);
      st.tp = Read16(code_, pc_ + 8);
      roles_[role] = st;
      stats_.vitals++;
      ev.kind = EventKind::Vitals;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.actor = role;
      ev.args[0] = st.hp;
      ev.args[1] = st.mp;
      ev.args[2] = st.tp;
      pc_ = nxt;
      return ev;
    }
    if (op == 0x61) {  // WaitMapMovie
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      pc_ = nxt;
      return ev;
    }
    if (op == 0x62) {  // SetMovieFrame
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "SET_MOVIE_FRAME truncated", static_cast<int>(pc_), op); return ev; }
      movieFrame_ = Read16(code_, pc_ + 2);
      pc_ = nxt;
      continue;
    }
    if (op == 0x63) {  // WaitMovieFrame：等帧号
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "WAIT_MOVIE_FRAME truncated", static_cast<int>(pc_), op); return ev; }
      stats_.waits++;
      ev.kind = EventKind::Wait;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      pc_ = nxt;
      return ev;
    }
    if (op == 0x90) {  // EndGame
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "END_GAME truncated", static_cast<int>(pc_), op); return ev; }
      ev.kind = EventKind::EndGame;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = Read16(code_, pc_ + 2);
      pc_ = nxt;
      return ev;
    }

    // ---------------- 外部动作 ----------------
    if (op == 0x1B) {
      if (pc_ + 14 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "CHANGE_SCENE truncated", static_cast<int>(pc_), op); return ev; }
      scene_ = Read16(code_, pc_ + 2);
      stats_.changeMaps++;
      ev.kind = EventKind::ChangeMap;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.mapId = scene_;
      ev.x = Read16(code_, pc_ + 4);
      ev.y = Read16(code_, pc_ + 6);
      // [op, map, x, y, act, action, direction]；0xFFFF = 保持现值。
      ev.act = Read16(code_, pc_ + 8);
      ev.action = Read16(code_, pc_ + 10);
      ev.dir = Read16(code_, pc_ + 12);
      if (ev.act == 0xFFFF) ev.act = -1;
      if (ev.action == 0xFFFF) ev.action = -1;
      if (ev.dir == 0xFFFF) ev.dir = -1;
      pc_ = nxt;
      return ev;
    }

    if (op == 0xA1) {
      if (pc_ + 4 > codeSize_) { stats_.decodeErrors++; Fail(&ev, "CALLSCRIPT truncated", static_cast<int>(pc_), op); return ev; }
      const int targetSid = Read16(code_, pc_ + 2);
      const Ref r = Resolve(targetSid);
      if (!r.ok) {
        Fail(&ev, "CALLSCRIPT target not found", static_cast<int>(pc_), op);
        return ev;
      }
      if (++callDepth_ > kMaxCallDepth) {
        Fail(&ev, "CALLSCRIPT depth exceeded", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.calls++;
      currentScriptId_ = targetSid;
      currentFileIdx_ = r.fileIdx;
      code_ = r.code;
      codeSize_ = r.size;
      pc_ = r.pc;
      speaker_ = -1;
      visits_.clear();  // 尾调用：不保留调用者的 pc
      continue;
    }

    // 0xAB / 0xAD 是「A/B 组提示文本」（写进存档的提示区，不开窗），
    // 0x7D AddLog 是「追加到对话记录」（也不开窗）。旧实现都当 Talk，
    // 会凭空多出一句台词。文本格式仍是 header + Big5 + %Q。
    if (op == 0xAB || op == 0xAD || op == 0x7D) {
      ev.kind = (op == 0x7D) ? EventKind::Log : EventKind::HintText;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = (op == 0xAB) ? 0 : (op == 0xAD ? 1 : 0);
      ev.text.assign(reinterpret_cast<const char*>(code_ + ins.textStart),
                     ins.textEnd - ins.textStart);
      if (op == 0x7D) stats_.logs++; else stats_.hintTexts++;
      pc_ = nxt;
      return ev;
    }

    if (IsTextOp(op)) {
      stats_.talks++;
      ev.kind = EventKind::Talk;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      // 0x59/0x5A/0x01/0x02/0x04/0x06 的 header 第二字是说话人；0x03 的
      // 0xFFF0 是颜色/位置类控制码，0x7D/0xAB/0xAD 的 header 只有 2 字节，
      // 这三种情况回落到最近一次 0x5B 的 speaker。
      int hdrActor = -1;
      switch (op) {
        case 0x01:
        case 0x02:
        case 0x04:
        case 0x06:
        case 0x59:
        case 0x5A:
          if (pc_ + 4 <= codeSize_) hdrActor = Read16(code_, pc_ + 2);
          break;
        default:
          break;
      }
      ev.actor = (hdrActor >= 0 && hdrActor < 10000) ? hdrActor : speaker_;
      ev.text.assign(reinterpret_cast<const char*>(code_ + ins.textStart),
                     ins.textEnd - ins.textStart);
      pc_ = nxt;
      return ev;
    }

    if (op == 0x0E) {
      // 原版是「等某角色的对话窗关掉」，操作数是角色 id；0xFFF0 = 当前事件角色。
      // 旧实现只发通用 Wait，引擎 PumpStory 直接忽略 → 不会等。
      stats_.waits++;
      ev.kind = EventKind::WaitDialog;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.actor = (pc_ + 4 <= codeSize_) ? Read16(code_, pc_ + 2) : -1;
      pc_ = nxt;
      return ev;
    }

    if (op == 0x14 || op == 0xA9) {
      stats_.moves++;
      const int cnt = Read16(code_, pc_ + 2) & 0x3FFF;
      ev.kind = EventKind::MoveNpc;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = cnt;
      ev.actor = (cnt > 0 && pc_ + 4 <= codeSize_) ? Read16(code_, pc_ + 4) : -1;
      pc_ = nxt;
      return ev;
    }

    if (op == 0x72 || op == 0x89) {
      // 0x72 读 3 个字：曲1、曲2、marks（两首都进剧情播放列表）。
      // 旧实现只取第 1 字，丢掉第二首与重复/淡出 marks。
      ev.kind = EventKind::Music;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      if (op == 0x72 && pc_ + 8 <= codeSize_) {
        ev.value = Read16(code_, pc_ + 2);
        ev.value2 = Read16(code_, pc_ + 4);
        ev.marks = Read16(code_, pc_ + 6);
      } else {
        ev.value = -1;  // 0x89 StopMusic：恢复地图曲
      }
      pc_ = nxt;
      return ev;
    }

    if (op == 0x3B) {
      ev.kind = EventKind::Sfx;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = (pc_ + 4 <= codeSize_) ? Read16(code_, pc_ + 2) : -1;
      pc_ = nxt;
      return ev;
    }

    // ---------------- 0x80 ADD ITEM ----------------
    // [op, item(u16), count(i16)]；count>0 加、<0 减、=0 清。
    // VM 内 items_ 只是镜像：引擎收到 Item 事件后改真背包，再 SetItem 同步回来。
    if (op == 0x80) {
      if (pc_ + 6 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "ADD_ITEM operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int itemId = Read16(code_, pc_ + 2);
      const int count = ReadS16(code_, pc_ + 4);
      int now = Item(itemId);
      if (count > 0) now += count;
      else if (count < 0) now = (now + count < 0) ? 0 : now + count;
      else now = 0;
      SetItem(itemId, now);
      stats_.itemsAdded++;
      ev.kind = EventKind::Item;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = itemId;
      ev.value2 = count;
      pc_ = nxt;
      return ev;
    }

    // ---------------- 0x58 BATTLE ----------------
    // 4 字节：u16 op(0x0058) + u16 sceneId（encounter_probe 实测，全量 54 条，
    // 操作数全部是 battle.ffd 的剧情/Boss 场景）。这里只产出事件，不开战也不阻塞：
    // pc_ 已指向下一条，引擎在战斗结束后继续 Step() 同一脚本即可（StoryVm 是有状态的，
    // 只要不 Reset 就不会从头跑）。
    if (op == 0x58) {
      if (pc_ + 4 > codeSize_) {
        stats_.decodeErrors++;
        Fail(&ev, "BATTLE operand truncated", static_cast<int>(pc_), op);
        return ev;
      }
      const int sceneId = Read16(code_, pc_ + 2);
      if (sceneId <= 0) {
        stats_.decodeErrors++;
        Fail(&ev, "BATTLE sceneId == 0", static_cast<int>(pc_), op);
        return ev;
      }
      stats_.battles++;
      ev.kind = EventKind::Battle;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.value = sceneId;   // battle.ffd 的 sceneId，喂 BattleStartScene()
      ev.mapId = scene_;    // 当前脚本记录的场景，方便日志
      pc_ = nxt;
      return ev;
    }

    if (op == 0x60 || op == 0xC2) {
      ev.kind = (op == 0xC2) ? EventKind::Movie : EventKind::Anim;
      ev.scriptId = currentScriptId_;
      ev.pc = static_cast<int>(pc_);
      ev.op = op;
      ev.text.assign(reinterpret_cast<const char*>(code_ + ins.textStart),
                     ins.textEnd - ins.textStart);
      if (op == 0x60) {
        // 0x60 MapMovie 的名字前缀：'%' = 不淡入，'*' = 淡出变暗，都不能进路径。
        // 实测样本 "%*STORY-4.ANI"（talk1 sid343 pc=0x34330）。
        std::size_t i = 0;
        while (i < ev.text.size() && (ev.text[i] == '%' || ev.text[i] == '*')) ++i;
        if (i != 0) ev.text.erase(0, i);
      }
      pc_ = nxt;
      return ev;
    }

    // ---------------- 已解码但语义未实现的 opcode ----------------
    // 0x3F/0x85/0x07/0x51/... 等：长度已知，安全跳过。
    // 剩余清单见 MERGE.md §5。
    pc_ = nxt;
  }
}

// ---------------------------------------------------------------------------
// flags / vars
// ---------------------------------------------------------------------------
bool StoryVm::Flag(int id) const {
  if (id < 0 || id >= kFlagCount) return false;
  return ((flags_[id >> 3] >> (id & 7)) & 1u) != 0;
}

bool StoryVm::SetFlag(int id, bool on) {
  if (id < 0 || id >= kFlagCount) return false;
  if (on) {
    flags_[id >> 3] = static_cast<uint8_t>(flags_[id >> 3] | (1u << (id & 7)));
  } else {
    flags_[id >> 3] = static_cast<uint8_t>(flags_[id >> 3] & ~(1u << (id & 7)));
  }
  return true;
}

int StoryVm::Var(int id) const {
  if (id < 0 || id >= kVarCount) return 0;
  return vars_[id];
}

bool StoryVm::SetVar(int id, int value) {
  if (id < 0 || id >= kVarCount) return false;
  vars_[id] = value;
  return true;
}

bool StoryVm::AddVar(int id, int value) {
  if (id < 0 || id >= kVarCount) return false;
  // 原版 AddVariable 是 variable += value，不封顶（只有减法归 0）。
  const int64_t sum = static_cast<int64_t>(vars_[id]) + value;
  vars_[id] = static_cast<int32_t>(sum);
  return true;
}

bool StoryVm::SubVar(int id, int value) {
  if (id < 0 || id >= kVarCount) return false;
  if (static_cast<int64_t>(vars_[id]) < value) {
    vars_[id] = 0;
  } else {
    vars_[id] = static_cast<int32_t>(vars_[id] - value);
  }
  return true;
}

int StoryVm::Item(int itemId) const {
  auto it = items_.find(itemId);
  return it == items_.end() ? 0 : it->second;
}

bool StoryVm::SetItem(int itemId, int count) {
  if (itemId < 0 || count < 0) return false;
  items_[itemId] = count;
  return true;
}

StoryVm::RoleState StoryVm::RoleStateOf(int roleId) const {
  auto it = roles_.find(roleId);
  return it == roles_.end() ? RoleState{} : it->second;
}

bool StoryVm::SetRoleState(int roleId, const RoleState& state) {
  if (roleId < 0) return false;
  roles_[roleId] = state;
  return true;
}

bool StoryVm::RolePresent(int roleId) const {
  auto it = roles_.find(roleId);
  return it != roles_.end() && it->second.present;
}

bool StoryVm::SetRolePresent(int roleId, bool present) {
  if (roleId < 0) return false;
  roles_[roleId].present = present;
  return true;
}

// 角色变量：每角色一个 u16；变量 1 = 低字节，变量 2 = 高字节。
// 证据：talk1..4 的 458 条 0xC5..0xCA 里变量只有 1/2（C5: 179/5,
// C6: 41/1, C8: 186/12），值域 0..100 —— 与 maps.dat 角色记录的 2 字节一致。
int StoryVm::RoleVar(int roleId, int varId) const {
  auto it = roleVarWords_.find(roleId);
  if (it == roleVarWords_.end()) return 0;
  if (varId == 1) return it->second & 0xFF;
  if (varId == 2) return (it->second >> 8) & 0xFF;
  return 0;
}

bool StoryVm::SetRoleVar(int roleId, int varId, int value) {
  if (roleId < 0 || (varId != 1 && varId != 2)) return false;
  int& word = roleVarWords_[roleId];
  if (varId == 1) {
    word = (word & 0xFF00) | (value & 0xFF);
  } else {
    word = (word & 0x00FF) | ((value & 0xFF) << 8);
  }
  return true;
}

bool StoryVm::AddRoleVar(int roleId, int varId, int delta) {
  if (roleId < 0 || (varId != 1 && varId != 2)) return false;
  return SetRoleVar(roleId, varId, RoleVar(roleId, varId) + delta);
}

bool StoryVm::SubRoleVar(int roleId, int varId, int delta) {
  if (roleId < 0 || (varId != 1 && varId != 2)) return false;
  return SetRoleVar(roleId, varId, RoleVar(roleId, varId) - delta);
}

std::vector<std::pair<int, int>> StoryVm::RoleVarWords() const {
  std::vector<std::pair<int, int>> out;
  out.reserve(roleVarWords_.size());
  for (const auto& kv : roleVarWords_) out.emplace_back(kv.first, kv.second);
  return out;
}

bool StoryVm::SetRoleVarWords(const std::vector<std::pair<int, int>>& words) {
  roleVarWords_.clear();
  for (const auto& kv : words) {
    if (kv.first < 0) return false;
    roleVarWords_[kv.first] = kv.second & 0xFFFF;
  }
  return true;
}

void StoryVm::ClearRoleVars() { roleVarWords_.clear(); }

int StoryVm::RoleTalkScript(int roleId) const {
  auto it = roleTalkScript_.find(roleId);
  return it == roleTalkScript_.end() ? -1 : it->second;
}

void StoryVm::SetRoleTalkScript(int roleId, int scriptId) {
  roleTalkScript_[roleId] = scriptId;
}

void StoryVm::SetChoice(int index) { choice_ = index; }

void StoryVm::SetChoiceSource(std::function<int(int)> fn) { choiceSource_ = std::move(fn); }

void StoryVm::SetRandomSource(std::function<int(int)> fn) { random_ = std::move(fn); }

void StoryVm::SetTileSize(int pixels) {
  if (pixels > 0) tileSize_ = pixels;
}

int StoryVm::NextRandom(int n) {
  if (n <= 0) return 0;
  if (random_) {
    const int v = random_(n);
    if (v < 0) return 0;
    if (v >= n) return n - 1;
    return v;
  }
  // xorshift32，确定性，便于回放复现。
  uint32_t x = randomState_;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  randomState_ = (x == 0) ? 0x2545F491u : x;
  return static_cast<int>(randomState_ % static_cast<uint32_t>(n));
}

void StoryVm::RecordJump(int op, int pc, int target, int role, int role2, int var,
                         int value, int limit, bool taken) {
  if (jumpLog_.size() >= 16384) return;
  JumpHit h;
  h.op = op;
  h.scriptId = currentScriptId_;
  h.pc = pc;
  h.target = target;
  h.role = role;
  h.role2 = role2;
  h.var = var;
  h.value = value;
  h.limit = limit;
  h.taken = taken;
  jumpLog_.push_back(h);
}

bool StoryVm::JumpTo(Event* ev, std::size_t target, const char* what, int pc, int op) {
  if (!ValidateTarget(target, codeSize_)) {
    stats_.badTargets++;
    Fail(ev, std::string(what) + " target out of range", pc, op);
    return false;
  }
  pc_ = target;
  stats_.jumpsTaken++;
  return true;
}

void StoryVm::ClearItems() { items_.clear(); }

std::vector<std::pair<int, int>> StoryVm::ItemsSnapshot() const {
  std::vector<std::pair<int, int>> out;
  out.reserve(items_.size());
  for (const auto& kv : items_) out.emplace_back(kv.first, kv.second);
  return out;
}

bool StoryVm::SetFlagsData(const uint8_t* data, std::size_t bytes) {
  if (data == nullptr || bytes != kFlagBytes) return false;
  std::memcpy(flags_, data, kFlagBytes);
  return true;
}

bool StoryVm::SetVarsData(const int32_t* data, std::size_t count) {
  if (data == nullptr || count != kVarCount) return false;
  std::memcpy(vars_, data, sizeof(int32_t) * kVarCount);
  return true;
}

std::vector<int> StoryVm::ImplementedOpcodes() {
  std::vector<int> ops = {
      0x01, 0x02, 0x03, 0x04, 0x05, 0x06,  // 对话窗口
      0x07, 0x08, 0x09,                    // 对话窗口选项
      0x0A, 0x0B,                          // 角色 action/direction
      0x0E,                                // WaitDialogClosed
      0x12,                                // ResumeMove
      0x0F,                                // Jump
      0x10, 0x11,                          // JumpIfMoveIdle / Running
      0x14,                                // MoveRoles
      0x15, 0x16,                          // JumpIf(Not)Flag
      0x17, 0x18,                          // JumpIfAll/AnyFlags
      0x19, 0x1A,                          // Set/ClearFlag
      0x1B,                                // ChangeMap
      0x1D, 0x1E, 0x1F,                    // Set/Add/SubVariable
      0x20, 0x21,                          // JumpIfVariableAt(Least/Most)
      0x26, 0x27, 0x28,                    // Remove/Show/PutRole
      0x29,                                // JumpByChoice
      0x2A, 0x2B, 0x2D,                    // 锁/解锁输入、SetAct
      0x33, 0x35,                          // WaitPan / WaitFade
      0x3B,                                // Sound
      0x43,                                // Wait（帧）
      0x57,                                // RandomJump
      0x58,                                // StartBattle
      0x59, 0x5A,                          // RecordDialog(Wait)
      0x5B,                                // RoleNamePlate
      0x51, 0x52,                          // HeadIn / HeadOut
      0x53, 0x54,                          // LineEffect / LineEffectMode
      0x56,                                // ChangeHead
      0x50,                                // DialogOverlay
      0x61, 0x62, 0x63,                    // 地图动画等待/定位帧
      0x60,                                // MapMovie
      0x64,                                // SetEvent
      0x69,                                // DialogSingleLine
      0x6A, 0x6B,                          // WaitAnimationA / WaitActRounds
      0x70,                                // WaitEffects
      0x72,                                // ChangeMusic
      0x76, 0x77,                          // CloseDialog / WaitDialogRead
      0x78,                                // SetActData
      0x79,                                // DialogBubble
      0x7A,                                // StopSkipping
      0x7D,                                // AddLog
      0x7E, 0x7F,                          // JumpIfAction(Not)
      0x80, 0x81, 0x82,                    // AddItem / JumpIf(No)Item
      0x89,                                // StopMusic
      0x90,                                // EndGame
      0x86,                                // ChangeVitals
      0x8B,                                // WaitDialogTyped
      0xA1,                                // OpenScript
      0xA3, 0xA4,                          // JumpIf(Not)Map
      0xA5, 0xA6,                          // JumpIfItemsAt(Least/Most)
      0xA0,                                // DialogCentred
      0xA9,                                // MoveRolesActing
      0xAB, 0xAD,                          // SetFileNameA/B
      0xC2,                                // PlayVideo
      0xC5, 0xC6, 0xC7,                    // Set/Add/SubRoleVariable
      0xC8, 0xC9, 0xCA,                    // JumpIfRoleVariable...
      0xCB,                                // SwitchRoleVariable
      0xCC,                                // JumpIfRolesApart
      0x0402,                              // SkipQuick (NOP)
  };
  std::sort(ops.begin(), ops.end());
  return ops;
}
