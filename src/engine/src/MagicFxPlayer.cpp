#include "MagicFxPlayer.h"

#include <algorithm>
#include <cstdio>

namespace tzh {

bool MagicFxPlayer::Load(const std::string& tswPath) {
  Stop();
  ForgetTextures();
  recordIndex_ = -1;
  for (CacheSlot& slot : cache_) {
    slot = CacheSlot{};
  }
  const bool ok = tsw_.Load(tswPath);
  if (!ok) {
    SDL_Log("magicfx: load failed %s", tswPath.c_str());
    return false;
  }
  SDL_Log("magicfx: all_magic.tsw 流式加载 OK records=%zu slots=%zu（只读头+TOC）",
          tsw_.Records().size(), tsw_.SlotCount());
  return true;
}

bool MagicFxPlayer::Play(uint32_t seq, int framesHint, float centerX, float centerY) {
  Stop();
  if (!Ready()) {
    return false;
  }
  const int idx = tsw_.IndexBySeq(seq);
  if (idx < 0) {
    SDL_Log("magicfx: seq %u 不在 TOC 里", seq);
    return false;
  }
  size_t realFrames = tsw_.FrameCount(static_cast<size_t>(idx));
  if (framesHint > 0 && static_cast<size_t>(framesHint) < realFrames) {
    realFrames = static_cast<size_t>(framesHint);
  }
  if (realFrames == 0) {
    return false;
  }
  recordIndex_ = idx;
  curSeq_ = seq;
  curFrame_ = 0;
  frameCount_ = realFrames;
  accMs_ = 0;
  centerX_ = centerX;
  centerY_ = centerY;
  nextSlot_ = 0;
  // 换 seq 必须清缓存：否则 (seq, frame=0) 会命中上一条法术的残帧。
  for (CacheSlot& s : cache_) {
    if (s.texture != nullptr) {
      SDL_DestroyTexture(s.texture);
      s.texture = nullptr;
    }
    s.valid = false;
    s.frame = 0;
  }
  // 先解第 0 帧：解不出就别进演出态（调用方会立即结算，不会卡战斗）。
  CacheSlot* slot = nullptr;
  if (!DecodeInto(0, &slot)) {
    SDL_Log("magicfx: seq %u 第 0 帧解码失败", seq);
    recordIndex_ = -1;
    frameCount_ = 0;
    return false;
  }
  active_ = true;
  SDL_Log("magicfx: play seq=%u frames=%zu center=(%.0f,%.0f) frameMs=%d（工程默认值，原版 UNKNOWN）",
          seq, frameCount_, centerX_, centerY_, kFrameMs);
  return true;
}

void MagicFxPlayer::Stop() {
  active_ = false;
  curFrame_ = 0;
  accMs_ = 0;
}

void MagicFxPlayer::Update(uint32_t dtMs) {
  if (!active_) {
    return;
  }
  accMs_ += static_cast<int>(dtMs);
  while (accMs_ >= kFrameMs) {
    accMs_ -= kFrameMs;
    if (curFrame_ + 1 < frameCount_) {
      ++curFrame_;
    } else {
      active_ = false;   // 最后一帧已展示满 kFrameMs
      return;
    }
  }
}

MagicFxPlayer::CacheSlot* MagicFxPlayer::FindFrame(size_t frame) {
  for (CacheSlot& slot : cache_) {
    if (slot.valid && slot.frame == frame) {
      return &slot;
    }
  }
  return nullptr;
}

bool MagicFxPlayer::DecodeInto(size_t frame, CacheSlot** out) {
  if (out == nullptr || recordIndex_ < 0) {
    return false;
  }
  if (CacheSlot* hit = FindFrame(frame)) {
    *out = hit;
    return true;
  }
  CacheSlot& slot = cache_[nextSlot_];
  nextSlot_ = (nextSlot_ + 1) % kCacheSlots;
  if (slot.texture != nullptr) {
    SDL_DestroyTexture(slot.texture);
    slot.texture = nullptr;
  }
  slot.valid = false;
  if (!tsw_.DecodeFrame(static_cast<size_t>(recordIndex_), frame, &slot.image)) {
    return false;
  }
  slot.frame = frame;
  slot.valid = true;
  *out = &slot;
  return true;
}

SDL_Texture* MagicFxPlayer::TextureFor(SDL_Renderer* renderer, CacheSlot* slot) {
  if (renderer == nullptr || slot == nullptr || !slot->valid) {
    return nullptr;
  }
  if (slot->texture != nullptr) {
    return slot->texture;
  }
  SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                       SDL_TEXTUREACCESS_STATIC, static_cast<int>(slot->image.width),
                                       static_cast<int>(slot->image.height));
  if (tex == nullptr) {
    return nullptr;
  }
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  SDL_UpdateTexture(tex, nullptr, slot->image.pixels.data(),
                    static_cast<int>(slot->image.width) * 4);
  slot->texture = tex;
  return tex;
}

void MagicFxPlayer::Draw(SDL_Renderer* renderer) {
  if (!active_ || renderer == nullptr) {
    return;
  }
  if (curFrame_ >= frameCount_) {
    return;
  }
  CacheSlot* slot = nullptr;
  if (!DecodeInto(curFrame_, &slot)) {
    return;
  }
  SDL_Texture* tex = TextureFor(renderer, slot);
  if (tex == nullptr) {
    return;
  }
  // 按画布中心对齐（不是按不透明包围盒，否则同一法术会逐帧抖动）；首帧全透明也要照常占时间轴。
  const float w = static_cast<float>(slot->image.width) * kScale;
  const float h = static_cast<float>(slot->image.height) * kScale;
  SDL_FRect dst{centerX_ - w * 0.5f, centerY_ - h * 0.5f, w, h};
  SDL_RenderTexture(renderer, tex, nullptr, &dst);
}

void MagicFxPlayer::ForgetTextures() {
  for (CacheSlot& slot : cache_) {
    if (slot.texture != nullptr) {
      SDL_DestroyTexture(slot.texture);
      slot.texture = nullptr;
    }
  }
}

}  // namespace tzh
