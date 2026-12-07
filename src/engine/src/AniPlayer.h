#pragma once

// .Ani 过场动画播放器（格式由 movie_probe 代理实测破解，见 tools/data/stats/movie_probe/findings.md）
//
// 文件结构：
//   头 24 字节：+0 "ANI\0" | +4 帧数(u32) | +8 bpp(u16) | +0xA 宽 | +0xC 高 | +0x14 调色板 flag
//   帧记录从 0x18 起首尾相接：{u32 decomp_size, u32 span_count, u32 record_len} + LZO1X(record_len-12)
//   LZO 解出的是「span 表」：{u32 span_len(含 8B 头), u32 dst, span_len-8 字节像素}
//     bpp=8  → dst 以 2 字节为单位，字节偏移 = dst/2
//     bpp=16 → dst 就是字节偏移
//   span_count==0 && record_len==12 → 本帧无变化（沿用上一帧）
//   调色板：flag==0 取文件最后 768B；否则 [size-(1024+flag*768), +768)
//   调色板项是 RGB888，引擎里按 RGB555 思路转 RGBA。

#include <cstdint>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

namespace tzh {

class AniPlayer {
 public:
  bool Load(const std::string& path);
  bool IsPlaying() const { return playing_; }
  int FrameCount() const { return frameCount_; }
  int CurrentFrame() const { return cur_; }
  int Width() const { return w_; }
  int Height() const { return h_; }

  void Play(int startFrame = 0);
  void Stop();
  // 推进时间；播完自动停，返回 true 表示这一帧画面已更新
  bool Update(uint32_t dtMs);
  void Draw(SDL_Renderer* renderer, int viewW, int viewH);

 private:
  bool DecodeFrame(int index);
  void UploadTexture();

  std::vector<uint8_t> data_;
  std::vector<uint32_t> recOff_;
  std::vector<uint8_t> raw_;      // 当前帧的原始像素缓冲（w*h*bpp/8）
  std::vector<uint8_t> lzoBuf_;   // LZO 输出缓冲
  std::vector<uint8_t> palette_;  // 256 * RGBA
  std::vector<uint8_t> rgba_;     // 转换后的 RGBA（w*h*4）

  SDL_Texture* tex_ = nullptr;
  int w_ = 0, h_ = 0, bpp_ = 8;
  int frameCount_ = 0;
  int paletteFlag_ = 0;
  int cur_ = 0;
  int accMs_ = 0;
  int fps_ = 15;   // .Ani 头里没有 fps，按 15fps（代理推断，待反汇编核准）
  bool playing_ = false;
};

}  // namespace tzh
