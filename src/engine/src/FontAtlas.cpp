#include "FontAtlas.h"

#include "Font8x8.h"

#include <vector>

namespace tzh {

bool FontAtlas::Init(SDL_Renderer* renderer) {
  constexpr int kCols = 16;
  constexpr int kRows = 6;
  constexpr int kGlyph = 8;
  std::vector<uint8_t> pixels(static_cast<size_t>(kCols * kGlyph) * kRows * kGlyph * 4, 0);
  for (int gi = 0; gi < 96; ++gi) {
    const int gx = gi % kCols;
    const int gy = gi / kCols;
    for (int y = 0; y < kGlyph; ++y) {
      const uint8_t bits = kFont8x8[gi][y];
      for (int x = 0; x < kGlyph; ++x) {
        if ((bits & (1u << x)) == 0) {
          continue;
        }
        const size_t px = static_cast<size_t>(gx * kGlyph + x);
        const size_t py = static_cast<size_t>(gy * kGlyph + y);
        uint8_t* dst = &pixels[(py * kCols * kGlyph + px) * 4];
        dst[0] = 255;
        dst[1] = 255;
        dst[2] = 255;
        dst[3] = 255;
      }
    }
  }
  texture_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                               kCols * kGlyph, kRows * kGlyph);
  if (texture_ == nullptr) {
    return false;
  }
  SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_BLEND);
  SDL_UpdateTexture(texture_, nullptr, pixels.data(), kCols * kGlyph * 4);
  return true;
}

void FontAtlas::DrawText(SDL_Renderer* renderer, int x, int y, int scale, const std::string& text,
                         Uint8 alpha) const {
  if (texture_ == nullptr) {
    return;
  }
  if (alpha != 255) {
    SDL_SetTextureAlphaMod(texture_, alpha);
  }
  int cx = x;
  for (char ch : text) {
    const unsigned c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c > 0x7E) {
      cx += 8 * scale;
      continue;
    }
    const int gi = static_cast<int>(c) - 0x20;
    SDL_FRect src{static_cast<float>((gi % 16) * 8), static_cast<float>((gi / 16) * 8), 8.0f, 8.0f};
    SDL_FRect dst{static_cast<float>(cx), static_cast<float>(y), 8.0f * scale, 8.0f * scale};
    SDL_RenderTexture(renderer, texture_, &src, &dst);
    cx += 8 * scale;
  }
  if (alpha != 255) {
    SDL_SetTextureAlphaMod(texture_, 255);
  }
}

bool FontAtlas::Rebuild(SDL_Renderer* renderer) {
  texture_ = nullptr;  // 旧纹理属于已销毁的 renderer，不能再 Destroy
  return Init(renderer);
}

void FontAtlas::Destroy() {
  if (texture_ != nullptr) {
    SDL_DestroyTexture(texture_);
    texture_ = nullptr;
  }
}

}  // namespace tzh
