#include "AniPlayer.h"

#include "Lzo.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace tzh {
namespace {

uint32_t RdU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t RdU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

}  // namespace

bool AniPlayer::Load(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) {
    SDL_Log("ani: open failed %s", path.c_str());
    return false;
  }
  std::fseek(f, 0, SEEK_END);
  const long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz < 32) {
    std::fclose(f);
    return false;
  }
  data_.resize(static_cast<size_t>(sz));
  const size_t got = std::fread(data_.data(), 1, data_.size(), f);
  std::fclose(f);
  if (got != data_.size()) {
    return false;
  }

  const uint8_t* d = data_.data();
  if (std::memcmp(d, "ANI", 3) != 0) {
    SDL_Log("ani: %s 不是 ANI 文件", path.c_str());
    return false;
  }
  frameCount_ = static_cast<int>(RdU32(d + 4));
  bpp_ = RdU16(d + 8);
  w_ = RdU16(d + 0xA);
  h_ = RdU16(d + 0xC);
  paletteFlag_ = RdU16(d + 0x14);
  if (w_ <= 0 || h_ <= 0 || frameCount_ <= 0 || (bpp_ != 8 && bpp_ != 16)) {
    SDL_Log("ani: 头异常 frames=%d bpp=%d %dx%d", frameCount_, bpp_, w_, h_);
    return false;
  }

  // 帧记录链
  recOff_.clear();
  size_t off = 0x18;
  const size_t want = static_cast<size_t>(w_) * static_cast<size_t>(h_) * bpp_ / 8;
  while (static_cast<int>(recOff_.size()) < frameCount_ && off + 12 <= data_.size()) {
    recOff_.push_back(static_cast<uint32_t>(off));
    const uint32_t recLen = RdU32(d + off + 8);
    if (recLen < 12 || off + recLen > data_.size()) {
      SDL_Log("ani: 记录越界 frame=%zu recLen=%u", recOff_.size() - 1, recLen);
      break;
    }
    off += recLen;
  }
  if (static_cast<int>(recOff_.size()) != frameCount_) {
    SDL_Log("ani: 帧记录只解析出 %zu / %d", recOff_.size(), frameCount_);
  }

  raw_.assign(want, 0);
  lzoBuf_.assign(want + 4096, 0);
  rgba_.assign(static_cast<size_t>(w_) * h_ * 4, 0);

  // 调色板
  palette_.assign(256 * 4, 0);
  if (bpp_ == 8) {
    size_t palOff = 0;
    if (paletteFlag_ == 0) {
      palOff = data_.size() >= 768 ? data_.size() - 768 : 0;
    } else {
      const size_t back = 1024 + static_cast<size_t>(paletteFlag_) * 768;
      palOff = data_.size() > back ? data_.size() - back : 0;
    }
    for (int i = 0; i < 256; ++i) {
      const uint8_t r = d[palOff + i * 3 + 0];
      const uint8_t g = d[palOff + i * 3 + 1];
      const uint8_t b = d[palOff + i * 3 + 2];
      palette_[i * 4 + 0] = r;
      palette_[i * 4 + 1] = g;
      palette_[i * 4 + 2] = b;
      palette_[i * 4 + 3] = 255;
    }
  }

  SDL_Log("ani: %s frames=%d bpp=%d %dx%d paletteFlag=%d", path.c_str(), frameCount_, bpp_, w_, h_,
          paletteFlag_);
  return true;
}

void AniPlayer::Play(int startFrame) {
  if (data_.empty() || frameCount_ <= 0) {
    return;
  }
  cur_ = (startFrame >= 0 && startFrame < frameCount_) ? startFrame : 0;
  accMs_ = 0;
  playing_ = true;
  DecodeFrame(cur_);
}

void AniPlayer::Stop() { playing_ = false; }

bool AniPlayer::Update(uint32_t dtMs) {
  if (!playing_) {
    return false;
  }
  accMs_ += static_cast<int>(dtMs);
  const int frameMs = 1000 / (fps_ > 0 ? fps_ : 15);
  bool drew = false;
  while (accMs_ >= frameMs) {
    accMs_ -= frameMs;
    ++cur_;
    if (cur_ >= frameCount_) {
      playing_ = false;
      --cur_;
      return drew;
    }
    DecodeFrame(cur_);
    drew = true;
  }
  return drew;
}

bool AniPlayer::DecodeFrame(int index) {
  if (index < 0 || index >= static_cast<int>(recOff_.size())) {
    return false;
  }
  const uint8_t* d = data_.data();
  const size_t off = recOff_[static_cast<size_t>(index)];
  const uint32_t decompSize = RdU32(d + off);
  const uint32_t spanCount = RdU32(d + off + 4);
  const uint32_t recLen = RdU32(d + off + 8);
  if (spanCount == 0 && recLen == 12) {
    UploadTexture();   // 无变化帧：沿用上一帧
    return true;
  }
  size_t outLen = 0;
  const size_t cap = std::min<size_t>(decompSize ? decompSize : lzoBuf_.size(), lzoBuf_.size());
  if (!LzoDecompress(d + off + 12, recLen - 12, lzoBuf_.data(), cap, &outLen)) {
    SDL_Log("ani: LZO 解压失败 frame=%d", index);
    return false;
  }

  const size_t bytesPerPixel = static_cast<size_t>(bpp_) / 8;
  size_t p = 0;
  while (p + 8 <= outLen) {
    const uint32_t spanLen = RdU32(lzoBuf_.data() + p);
    const uint32_t dst = RdU32(lzoBuf_.data() + p + 4);
    if (spanLen < 8 || p + spanLen > outLen) {
      break;
    }
    const size_t pixBytes = spanLen - 8;
    size_t byteOff = (bpp_ == 8) ? (static_cast<size_t>(dst) / 2) : static_cast<size_t>(dst);
    if (byteOff + pixBytes <= raw_.size()) {
      std::memcpy(raw_.data() + byteOff, lzoBuf_.data() + p + 8, pixBytes);
    }
    (void)bytesPerPixel;
    p += spanLen;
  }
  UploadTexture();
  return true;
}

void AniPlayer::UploadTexture() {
  const int n = w_ * h_;
  if (bpp_ == 8) {
    for (int i = 0; i < n; ++i) {
      const uint8_t idx = raw_[static_cast<size_t>(i)];
      std::memcpy(rgba_.data() + static_cast<size_t>(i) * 4, palette_.data() + idx * 4, 4);
    }
  } else {
    const uint16_t* src = reinterpret_cast<const uint16_t*>(raw_.data());
    for (int i = 0; i < n; ++i) {
      const uint16_t v = src[i];
      rgba_[static_cast<size_t>(i) * 4 + 0] = static_cast<uint8_t>(((v >> 10) & 0x1F) << 3);
      rgba_[static_cast<size_t>(i) * 4 + 1] = static_cast<uint8_t>(((v >> 5) & 0x1F) << 3);
      rgba_[static_cast<size_t>(i) * 4 + 2] = static_cast<uint8_t>((v & 0x1F) << 3);
      rgba_[static_cast<size_t>(i) * 4 + 3] = 255;
    }
  }
  if (tex_ == nullptr) {
    // 惰性创建纹理（第一帧时才知道 renderer 是否可用，由调用方传入 renderer 到 Draw 里创建更稳）
    return;
  }
  SDL_UpdateTexture(tex_, nullptr, rgba_.data(), w_ * 4);
}

void AniPlayer::Draw(SDL_Renderer* renderer, int viewW, int viewH) {
  if (renderer == nullptr || w_ <= 0 || h_ <= 0) {
    return;
  }
  if (tex_ == nullptr) {
    tex_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w_, h_);
    if (tex_ == nullptr) {
      return;
    }
    SDL_SetTextureBlendMode(tex_, SDL_BLENDMODE_BLEND);
    UploadTexture();
  }
  // 等比铺满高度、水平居中
  const float s = static_cast<float>(viewH) / static_cast<float>(h_);
  const float dw = static_cast<float>(w_) * s;
  SDL_FRect dst{(static_cast<float>(viewW) - dw) / 2.0f, 0.0f, dw, static_cast<float>(viewH)};
  SDL_RenderTexture(renderer, tex_, nullptr, &dst);
}

}  // namespace tzh
