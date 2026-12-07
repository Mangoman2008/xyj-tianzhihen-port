#pragma once

// MagicFxPlayer —— all_magic.tsw 的法术动画播放器（D03 法术动画）
//
// 数据链：spellId -> MagicArt.gen.h 的 kMagicAnims[].seq -> TswFile::IndexBySeq(seq)
//         -> TswFile::DecodeFrame(recordIndex, frame)（单帧 seek，不整条解码）
//
// 内存：TswFile 只常驻 28 B 头 + TOC；本类只缓存最近 4 帧（环形，key=frame）。
//       单帧最大 780x480 RGBA ≈ 1.43 MiB，4 帧 + LZO 缓冲约 7 MiB。
//
// 帧率：**UNKNOWN**。all_magic.tsw 里没有任何 fps/delay 字段（10,128 个描述符
//       逐个解析过），all_magic.act 也没解出时间码。kFrameMs=100 取自本工程既有
//       战斗节奏（原 MapScene.cpp 的 frameMs=100），是**工程默认值，不是原版真值**。
//
// 红线：447 MB 的 all_magic.tsw 只允许 seek 单条/单帧，任何地方都不整读。

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "TswFile.h"

namespace tzh {

class MagicFxPlayer {
 public:
  // UNKNOWN（见文件头）：原版每帧时长未解出，这是工程默认值。
  static constexpr int kFrameMs = 100;
  // 战斗画面统一 640x480 -> 960x720（与 BattleStartScene/BattleDraw 的 1.5 一致）。
  static constexpr float kScale = 1.5f;
  static constexpr int kCacheSlots = 4;

  bool Load(const std::string& tswPath);
  bool Ready() const { return !tsw_.Records().empty(); }

  // 从 seq 起播。framesHint 来自 kMagicAnims（真实帧数，用 TswFile::FrameCount 复核）。
  // 返回 false 表示这张表里没有该 seq / 解不出第 0 帧 —— 调用方应按"无动画"立即结算。
  bool Play(uint32_t seq, int framesHint, float centerX, float centerY);
  void Stop();
  bool Active() const { return active_; }

  // 推进时间轴；播完（最后一帧也停留过 kFrameMs）后 Active() 变 false。
  void Update(uint32_t dtMs);

  // 画布中心对齐到 (centerX,centerY)。纹理按需创建，随环形缓存淘汰。
  void Draw(SDL_Renderer* renderer);

  // renderer 销毁/重建时调用：只丢纹理，保留已解码像素与播放状态。
  void ForgetTextures();

  int CurrentSeq() const { return static_cast<int>(curSeq_); }
  size_t CurrentFrame() const { return curFrame_; }
  size_t FrameCount() const { return frameCount_; }

 private:
  struct CacheSlot {
    bool valid = false;
    size_t frame = 0;
    RgbaImage image;
    SDL_Texture* texture = nullptr;
  };

  bool DecodeInto(size_t frame, CacheSlot** out);
  CacheSlot* FindFrame(size_t frame);
  SDL_Texture* TextureFor(SDL_Renderer* renderer, CacheSlot* slot);

  TswFile tsw_;
  int recordIndex_ = -1;
  uint32_t curSeq_ = 0;
  size_t curFrame_ = 0;
  size_t frameCount_ = 0;
  int accMs_ = 0;
  bool active_ = false;
  float centerX_ = 0.0f;
  float centerY_ = 0.0f;
  size_t nextSlot_ = 0;
  CacheSlot cache_[kCacheSlots];
};

}  // namespace tzh
