// StoryVm.h -- SWD3E (轩辕剑叁外传·天之痕) 对话脚本 VM，14-bit opcode。
//
// 设计目标：可直接拷进引擎，不依赖引擎其它头文件。
// 只做「脚本解释 + 事件产出」，不碰渲染/输入/音频。
//
// 编码要点（详见 MERGE.md / REPORT.md）：
//   * talk1.dat..talk4.dat: 512 B prologue + slot 偏移表 + 脚本体
//   * 指令 u16，op = word & 0x3FFF，高 2 位属性未验证
//   * 跳转目标 = 相对 body 起点（文件 0x200）的字节偏移
//   * 结束：0xFFFF / 0x3FFF / 0x0000 / 0xFF00
//   * 旗标 1024 B = 8192 位；变量 int32[64]
//
// 线程模型：非线程安全，一个 MapScene 持有一个实例即可。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

class StoryVm {
 public:
  enum class EventKind {
    None,
    Talk,       // 说一句话；text 是 Big5 原始字节（引擎需自行转 UTF-8）
    ChangeMap,  // 0x1B；mapId/x/y 有效
    Battle,     // 0x58：u16 sceneId（battle.ffd 场景 id）；引擎开战，战后继续 Step
    Wait,       // 0x0E 或外部等待点
    MoveNpc,    // 0x14 / 0xA9
    Party,      // 预留：目前没有找到产生该事件的 opcode
    Item,       // 0x80：道具增删；value=itemId，value2=增量（i16）
    HintText,   // 0xAB / 0xAD：提示文本（A/B 组），value=0/1；不进对话窗
    Log,        // 0x7D：追加到对话记录；不进对话窗
    WaitDialog, // 0x0E/0x77/0x8B：等指定角色的对话窗关闭/读完/打字完；actor=角色（0xFFF0=当前）
    CloseDialog,// 0x76：关掉指定角色的对话窗
    Portrait,   // 0x51/0x52/0x56：头像进出/换头像
    Effect,     // 0x53/0x54：线条特效
    Vitals,     // 0x86：改角色 HP/MP/TP
    EndGame,    // 0x90：进结局
    End,        // 脚本正常结束
    Music,      // 0x72 / 0x89，value=track（-1 表示恢复场景 BGM）
    Sfx,        // 0x3B，value=all.snd 槽位
    Movie,      // 0xC2
    Anim,       // 0x60
    Error       // 解码/跳转/脚本 id 错误；detail 里给 pc/op
  };

  struct Event {
    EventKind kind = EventKind::None;
    int scriptId = -1;
    int pc = -1;
    int op = -1;
    int actor = -1;    // speaker / walk actor
    int mapId = -1;    // ChangeMap
    int x = 0;
    int y = 0;
    int value = 0;     // Music track1 / Sfx id / itemId / 其它
    int value2 = 0;    // 0x72: 第二首曲；0x80: 道具增量
    int marks = 0;     // 0x72: marks（bit0 重复、bit2 交还地图曲等）
    int args[6] = {0, 0, 0, 0, 0, 0};  // 0x53 特效 / 0x86 属性等附加参数
    int act = -1;      // 0x1B: 目标 act；-1 = 0xFFFF 保持
    int action = -1;   // 0x1B: 目标 action；-1 = 0xFFFF 保持
    int dir = -1;      // 0x1B: 目标 direction；-1 = 0xFFFF 保持
    std::string text;  // Talk: Big5 raw bytes; Movie/Anim: resource path
    std::string detail;
  };

  struct Stats {
    uint64_t instructions = 0;
    uint64_t talks = 0;
    uint64_t calls = 0;
    uint64_t setFlags = 0;
    uint64_t clearFlags = 0;
    uint64_t changeMaps = 0;
    uint64_t waits = 0;
    uint64_t moves = 0;
    uint64_t battles = 0;   // 0x58 产出的事件数
    uint64_t unknownOpcodes = 0;
    uint64_t decodeErrors = 0;
    uint64_t loopErrors = 0;
    uint64_t badTargets = 0;
    // P0-A：跳转类
    uint64_t jumpChoices = 0;     // 0x29 执行次数
    uint64_t jumpRandoms = 0;     // 0x57
    uint64_t jumpActions = 0;     // 0x7E/0x7F
    uint64_t jumpRoleVars = 0;    // 0xC8/0xC9/0xCA
    uint64_t jumpRoleSwitch = 0;  // 0xCB
    uint64_t jumpRolesApart = 0;  // 0xCC
    uint64_t jumpsTaken = 0;      // 上述任一实际跳了
    // P0-B：道具/角色变量
    uint64_t itemsAdded = 0;      // 0x80
    uint64_t itemJumps = 0;       // 0x81/0x82
    uint64_t roleVarWrites = 0;   // 0xC5/0xC6/0xC7
    // P0-C
    uint64_t hintTexts = 0;       // 0xAB/0xAD
    uint64_t logs = 0;            // 0x7D
    uint64_t dialogCloses = 0;    // 0x76
    uint64_t roleStateWrites = 0; // 0x0A/0x0B/0x0C/0x26/0x27/0x28/0x2D/0x78
    uint64_t portraits = 0;       // 0x51/0x52/0x56
    uint64_t effects = 0;         // 0x53/0x54
    uint64_t vitals = 0;          // 0x86
    // 每个 opcode 真正执行了多少次（不是静态出现次数）。覆盖率统计用。
    std::map<int, uint64_t> opHits;
  };

  // 每执行到一条跳转/条件跳就记一条，供验证脚本抽样（最多 16384 条）。
  struct JumpHit {
    int op = -1;
    int scriptId = -1;
    int pc = -1;
    int target = -1;
    int role = -1;
    int role2 = -1;
    int var = -1;
    int value = 0;   // 选项下标 / 随机下标 / 角色变量值 / action
    int limit = 0;   // 分支数 / 比较上限 / tiles
    bool taken = false;
  };

  StoryVm();
  ~StoryVm();

  StoryVm(const StoryVm&) = delete;
  StoryVm& operator=(const StoryVm&) = delete;

  // 加载单个 talk%d.dat。若同目录还有其它 talk*.dat，会一并加载（A1 跨文件调用需要）。
  bool Load(const std::string& datPath);

  // 加载目录下的 talk1.dat..talk4.dat（存在几个加载几个）。
  bool LoadAll(const std::string& dir);

  // 测试/调试用：注册一条内存脚本。scriptId 必须 >= 0。
  // body 的坐标与真实脚本体一致：跳转目标是相对 body[0] 的偏移。
  bool LoadScript(int scriptId, const std::vector<uint8_t>& body);

  // 清空 flags/vars/事件状态；不卸载已加载的 dat/测试脚本。
  void Reset();

  // 开始一个脚本；返回 Error 表示 scriptId 不存在。
  Event Start(int scriptId);

  // 继续执行，直到需要外部动作（Talk/ChangeMap/Wait/...）或 End/Error。
  Event Step();

  // 「启动并推进一步」：若当前不是 scriptId（或已结束），先 Start(scriptId)，
  // 然后立即执行到下一个外部事件为止。每次调用至少前进一步，返回值不会
  // 是 Start 的 EventKind::None（脚本不存在时返回 Error）。
  // 旧实现是 `return Start(scriptId)`，把 None 漏给调用方，导致事件泵
  // 把「还没开始」误判成「已结束」。
  Event Step(int scriptId);

  bool IsRunning() const { return active_; }
  int CurrentScript() const { return currentScriptId_; }

  // 所有真实脚本 id（已排序）。测试/工具用。
  std::vector<int> ScriptIds() const;

  // ---- 旗标：合法 id 0..8191；越界返回 false / 0，绝不越界写 ----
  bool Flag(int id) const;
  bool SetFlag(int id, bool on);

  // ---- 变量：合法 id 0..63；越界返回 false / 0 ----
  int Var(int id) const;
  bool SetVar(int id, int value);

  // 给 0x1E/0x1F 用；越界返回 false。加法不封顶（与原版一致），
  // 减法下限 0（原版 SubtractVariable 对负数归 0）。
  bool AddVar(int id, int value);
  bool SubVar(int id, int value);

  // 0xA5/0xA6 道具判断用；默认所有道具数量为 0。
  // 0x80 AddItem 会写这个镜像并产出 Item 事件；引擎的背包是权威，
  // 跑脚本前用 SetItem 把背包灌进来、收到 Item 事件后再改背包。
  int Item(int itemId) const;
  bool SetItem(int itemId, int count);
  void ClearItems();
  std::vector<std::pair<int, int>> ItemsSnapshot() const;

  // 0x10/0x11 移动状态、0x7E/0x7F action、0xCC 坐标用。
  // 默认角色不在场、不动、act/action/direction = -1、坐标 0。
  struct RoleState {
    bool present = false;   // 在场上（RemoveRole/ShowRole 会改）
    bool moving = false;    // 0x10/0x11：是否正在按脚本走位
    int act = -1;
    int action = -1;
    int direction = -1;
    int x = 0;
    int y = 0;
    int mapId = -1;
    int hp = -1;   // 0x86；-1 = 未知
    int mp = -1;
    int tp = -1;
  };
  RoleState RoleStateOf(int roleId) const;
  bool SetRoleState(int roleId, const RoleState& state);

  // 兼容旧接口：等价于 RoleState.present。
  bool RolePresent(int roleId) const;
  bool SetRolePresent(int roleId, bool present);

  // 0xC5..0xCA 角色变量。变量 1 = 低字节（好感度），变量 2 = 高字节；
  // 每个角色一个 u16，正好对上 maps.dat 角色记录里的 2 字节。
  int RoleVar(int roleId, int varId) const;
  bool SetRoleVar(int roleId, int varId, int value);
  bool AddRoleVar(int roleId, int varId, int delta);
  bool SubRoleVar(int roleId, int varId, int delta);
  // 0x64：角色被点击时要跑的脚本编号。
  void SetRoleTalkScript(int roleId, int scriptId);

  // 0x62 SetMovieFrame 设的当前帧（0x63 等它）。
  int MovieFrame() const { return movieFrame_; }
  void SetMovieFrame(int frame) { movieFrame_ = frame; }
  std::vector<std::pair<int, int>> RoleVarWords() const;
  bool SetRoleVarWords(const std::vector<std::pair<int, int>>& words);
  void ClearRoleVars();

  // 0x29 选项结果：下一次 JumpByChoice 用它做下标；跳完自动清零。
  void SetChoice(int index);
  int Choice() const { return choice_; }
  // 可选的选项来源：fn(count) 返回下标，优先于 SetChoice。引擎在玩家点选项时
  // 直接返回选择；测试可用它固定走「最后一个选项」等策略。
  void SetChoiceSource(std::function<int(int)> fn);
  // 0x57 随机源：fn(n) 返回 [0,n)。默认用内置 xorshift，测试可注入固定序列。
  void SetRandomSource(std::function<int(int)> fn);
  // 0xCC 距离比较的格子像素宽（原版 MapHeader::TileSize，默认 32）。
  void SetTileSize(int pixels);
  int TileSize() const { return tileSize_; }

  // 对话窗口状态：0x07/0x08/0x09/0x50/0x69/0x79/0x7A/0xA0 设置，
  // 下一次 Talk 事件之前查询。只做 VM 可见状态，不碰渲染。
  struct DialogState {
    bool noSkip = false;      // 0x07 DialogNoSkip
    bool timed = false;       // 0x08 DialogTimeout
    int timeout = 0;          // 0x08：1/10 秒
    bool noAdvance = false;   // 0x09 DialogNoAdvance
    bool overlay = false;     // 0x50 DialogOverlay
    bool singleLine = false;  // 0x69 DialogSingleLine
    bool bubble = false;      // 0x79 DialogBubble
    bool centred = false;     // 0xA0 DialogCentred
    bool skipAll = true;      // 0x7A StopSkipping 置 false
    bool inputLocked = false; // 0x2A/0x2B
  };
  const DialogState& Dialog() const { return dialog_; }

  // 0x64 SetEvent：角色 -> 事件脚本编号（引擎点 NPC 时跑别的脚本）。
  int RoleTalkScript(int roleId) const;

  const std::vector<JumpHit>& JumpLog() const { return jumpLog_; }
  void ClearJumpLog() { jumpLog_.clear(); }

  // 0x1B/0xA3/0xA4 当前场景。
  int Scene() const { return scene_; }
  void SetScene(int mapId) { scene_ = mapId; }

  const Stats& stats() const { return stats_; }

  // 有真实语义分支（控制流/状态/事件）的 opcode 列表，覆盖率统计用。
  static std::vector<int> ImplementedOpcodes();

  // 存档/读档用：1024 B flags + 64 * int32 vars。
  const uint8_t* FlagsData() const { return flags_; }
  bool SetFlagsData(const uint8_t* data, std::size_t bytes);
  const int32_t* VarsData() const { return vars_; }
  bool SetVarsData(const int32_t* data, std::size_t count);

 private:
  struct TalkFile {
    std::vector<uint8_t> body;      // 去掉 0x200 prologue
    std::vector<uint32_t> offsets;  // slot0..slotn
  };

  struct Insn {
    uint16_t op = 0;
    std::size_t size = 0;
    std::vector<uint32_t> ptrs;  // 跳转表目标（相对 pc）
    std::size_t textStart = 0;
    std::size_t textEnd = 0;
    bool hasText = false;
  };

  struct Ref {
    bool ok = false;
    int fileIdx = -1;       // 1..4；测试脚本为 -1
    int scriptId = -1;
    const uint8_t* code = nullptr;
    std::size_t size = 0;
    std::size_t pc = 0;
  };

  bool LoadOne(int fileIdx, const std::string& path);
  Ref Resolve(int scriptId) const;
  bool Decode(const uint8_t* b, std::size_t len, std::size_t pc, Insn* out) const;
  bool ValidateTarget(std::size_t target, std::size_t len) const;
  void Fail(Event* ev, const std::string& why, int pc, int op);
  int NextRandom(int n);
  bool JumpTo(Event* ev, std::size_t target, const char* what, int pc, int op);
  void RecordJump(int op, int pc, int target, int role, int role2, int var,
                  int value, int limit, bool taken);

  std::map<int, TalkFile> files_;
  std::map<int, std::vector<uint8_t>> testScripts_;
  std::string dir_;

  bool active_ = false;
  int currentScriptId_ = -1;
  int currentFileIdx_ = -1;
  const uint8_t* code_ = nullptr;
  std::size_t codeSize_ = 0;
  std::size_t pc_ = 0;
  // 同一 pc 允许被重复执行（合法的状态轮询循环），超过阈值才判死循环。
  std::map<uint64_t, int> visits_;
  int callDepth_ = 0;

  int speaker_ = -1;
  int scene_ = 0;
  uint8_t flags_[1024];
  int32_t vars_[64];
  std::map<int, int> items_;          // itemId -> 数量（VM 镜像）
  std::map<int, RoleState> roles_;    // roleId -> 在场/走位/act/坐标
  std::map<int, int> roleVarWords_;   // roleId -> u16（var1=低字节, var2=高字节）
  int choice_ = 0;                    // 0x29 选项下标
  std::function<int(int)> choiceSource_;  // 0x29 注入源
  std::function<int(int)> random_;    // 0x57 注入源；空则用内置 xorshift
  uint32_t randomState_ = 0x2545F491u;
  int tileSize_ = 32;                 // 0xCC
  DialogState dialog_;
  std::map<int, int> roleTalkScript_;  // 0x64
  int movieFrame_ = 0;                 // 0x62
  std::vector<JumpHit> jumpLog_;
  Stats stats_;
};
