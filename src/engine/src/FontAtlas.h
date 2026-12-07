#pragma once

#include <SDL3/SDL.h>

#include <string>

namespace tzh {

// 8x8 ASCII font atlas rendered once into a texture.
class FontAtlas {
 public:
  bool Init(SDL_Renderer* renderer);
  // renderer 被重建后调用：丢掉旧纹理，重新上传字形图集
  bool Rebuild(SDL_Renderer* renderer);
  void ForgetTexture() { texture_ = nullptr; }
  // alpha < 255 时只对本行生效：画完立刻复位成 255，
  // 免得把纹理的 alpha 留给下一次绘制（2026-12-05 中文整体变淡就是这类泄漏）。
  void DrawText(SDL_Renderer* renderer, int x, int y, int scale, const std::string& text,
                Uint8 alpha = 255) const;
  void Destroy();

 private:
  SDL_Texture* texture_ = nullptr;
};

}  // namespace tzh
