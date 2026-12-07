#pragma once

// =============================================================================
// BinkPlayer —— `.bik`（Bink 1）过场动画播放器
// =============================================================================
//
// 接口与 engine/src/AniPlayer.h 同形：Load / Play / Update / Draw / Stop / IsPlaying，
// 所以 MapScene 里 `ani_` 那一套调用点可以照抄一份给 `bik_`。
// 区别：.Ani 是自研 LZO 容器，.bik 走 FFmpeg 7.1 的 demuxer（bink）+ 解码器（binkvideo）。
//
// 已实测的前提（见 ../video_probe/ 与本文档同目录的 MERGE.md）：
//   * 12 个 .bik：640x480 / 30 fps / Bink 1（BIKi×10、BIKf×2）/ 合计 11415 帧
//   * 每文件 1 条 44100Hz 2ch RDFT 音轨 —— **本版不出声**（音频包读出来直接丢）
//   * 整片只有第 0 帧是关键帧 → 不支持从中间起播（Play(startFrame) 只接受 0）
//   * libavformat/libavcodec/libavutil/libswscale/libswresample 5 个 .so 必须打包
//
// 线程模型
// --------
//   主线程（SDL）                       解码线程（本类内部 1 个 std::thread）
//   ----------                          --------------------------------
//   Load()  打开 fmt/dec/sws             av_read_frame → send_packet
//   Play()  起线程、记 t0_               → receive_frame → sws_scale → scratch_
//   Update() 按绝对时钟取"该显示的那帧"   → 交换 pending/front（1 帧流控）
//   Draw()  只在主线程碰 SDL_Texture
//   Stop()  置 abort_ + join
//
//   * SDL_Texture 只在主线程创建/更新/销毁；解码线程只产出 CPU 侧 RGBA。
//   * 双缓冲：`front_`（主线程正在画）与 `ready_`（解码线程刚发布、等主线程取），
//     另有 `scratch_` 给 sws_scale 当输出（解码线程独占）。三者都靠 vector::swap
//     在 mutex 下交换指针，**不搬 1.2MB 像素**；主线程上传纹理时不持锁。
//   * 队列深度 = 1 帧。解码线程发布后要等主线程取走才继续，所以"解码快"不会囤帧，
//     Stop() 的最坏延迟也就是一次 sws_scale。
//
// 播放时钟
// --------
//   * 30/1 fps 来自 AVStream（不是写死的），due = (now - t0) * num / (1000 * den)，
//     用绝对时钟算，不做 "每帧 += 33ms"，否则 102 秒的 OP.bik 会漂 2~3 秒。
//   * 解码来不及（< 30fps）时**不加速、不跳时间轴**：到点的帧一到就显示，
//     落后的帧数记在 LateFrames()（诊断用）。
//   * 最后一帧显示后再保持 200ms 才把 playing_ 置 false，避免片尾一帧黑闪。
//
// 音频
// ----
//   * 本版明确**无声**：`av_read_frame` 读到的音频包直接 av_packet_unref 丢掉。
//     不解码、不重采样、不接 SDL_AudioStream。理由见 MERGE.md §风险 3；
//     真机上"有画面没声音"是预期行为，不是 bug。
//   * HasAudio() 只报告容器里有没有音轨（12/12 都是 true），不代表会出声。
//
// 失败语义
// --------
//   * Load() 返回 false = 文件打不开 / 没视频流 / 找不到 binkvideo 解码器。
//     **不要**静默黑屏：调用方记日志后继续剧情（过场不是必需路径）。
//   * 解码线程内部出错 → failed_ 置位、playing_ 变 false；LastError() 给原因。
//
// 用法（和 AniPlayer 一致）：
//     BinkPlayer bik;
//     if (bik.Load(path)) bik.Play(0);
//     if (bik.IsPlaying()) bik.Update(dtMs);          // 返回 true 表示换了新帧
//     if (bik.IsPlaying()) bik.Draw(renderer, 1280, 720);
//     bik.Stop();                                      // 幂等，析构也会调
//
// =============================================================================

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

// FFmpeg 头只在 .cpp 里 include；这里前向声明，避免把 av* 灌进 MapScene.h
// （MapScene.h 被十几个 TU include，FFmpeg 头体积不小且带一堆宏）。
struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace tzh {

class BinkPlayer {
 public:
  BinkPlayer() = default;
  ~BinkPlayer();

  BinkPlayer(const BinkPlayer&) = delete;
  BinkPlayer& operator=(const BinkPlayer&) = delete;

  // 打开 .bik：avformat_open_input + find_stream_info + 找 binkvideo + avcodec_open2。
  // 成功后才能 Play()；重复 Load 会先 Stop() 上一个。
  bool Load(const std::string& path);

  // 起解码线程。startFrame 只有 0 有效（Bink 1 整片只有第 0 帧是关键帧）；
  // 传非 0 时按 0 播并在日志里说明，不静默 seek 到花屏。
  void Play(int startFrame = 0);

  // 停：置 abort_ → 唤醒解码线程 → join → 关 ctx。幂等。
  void Stop();

  // 推进到"当前墙钟该显示的那帧"。返回 true = front_ 换了新帧（需要重传纹理）。
  // dtMs 只为与 AniPlayer 同签名保留，**不参与计时**（计时用绝对时钟）。
  bool Update(uint32_t dtMs);

  // 画到 renderer：等比铺满高度、水平居中（与 AniPlayer::Draw 同一套 letterbox）。
  // 640x480 在 1280x720 上 = 960x720 居中，左右各 160 黑边。
  void Draw(SDL_Renderer* renderer, int viewW, int viewH);

  // renderer 重建（Surface 失效）时调用：销毁属于旧 renderer 的纹理，
  // 下一帧 Draw 会按当前尺寸重建。**不**影响正在跑的播放。
  void ForgetTexture();

  bool IsPlaying() const { return playing_.load(std::memory_order_acquire); }
  // 播完（不是被 Stop 掉）为 true；调用方用它决定"片尾该继续脚本"。
  bool IsFinished() const { return finished_.load(std::memory_order_acquire); }
  bool Failed() const { return failed_.load(std::memory_order_acquire); }
  bool HasAudio() const { return hasAudio_; }   // 本版恒不出声，只报容器里有没有
  int Width() const { return w_; }
  int Height() const { return h_; }
  int FrameCount() const { return frameCount_; }
  int FpsNum() const { return fpsNum_; }
  int FpsDen() const { return fpsDen_; }
  // 诊断：解码落后帧数累计（不是主动丢帧，是解码跟不上 30fps 的累计差值）
  int LateFrames() const { return lateFrames_; }
  const char* LastError() const { return lastError_.c_str(); }

 private:
  void DecodeMain();
  bool OpenDecoder();
  // 解码线程：sws 转成 RGBA 写 scratch_，然后换给 ready_
  bool PublishFrame(const AVFrame* frame, int64_t index);
  void CloseAll();
  void ResetPlaybackState();
  // 只停线程 + 清交接槽，不关 fmt/dec（Play 换片/重播前用；Stop 会再 CloseAll）
  void StopThreadOnly();

  // ---- FFmpeg 侧（Load 里建、解码线程里用、Stop 里销毁）----
  AVFormatContext* fmt_ = nullptr;
  AVCodecContext* dec_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  SwsContext* sws_ = nullptr;
  int videoStream_ = -1;
  int audioPacketsDropped_ = 0;   // 本版丢掉音频包的数量（日志/诊断用）

  // ---- 帧缓冲（三块：sws 输出 / 待取 / 正在画）----
  std::vector<uint8_t> scratch_;   // 解码线程写，不共享
  std::vector<uint8_t> ready_;     // 交接槽（mutex 保护）
  std::vector<uint8_t> front_;     // 主线程读，用于上传纹理
  bool hasReady_ = false;          // ready_ 里有一帧待取
  int64_t readyIndex_ = -1;        // 该帧的帧序号（pkt->pts）
  int64_t frontIndex_ = -1;        // 正在画的帧序号
  int64_t nextIndex_ = 0;          // pts 缺失时的自增计数
  int w_ = 0, h_ = 0;
  int fpsNum_ = 30, fpsDen_ = 1;
  int frameCount_ = 0;
  bool hasAudio_ = false;

  // ---- 播放状态 ----
  std::thread thread_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::atomic<bool> playing_{false};
  std::atomic<bool> abort_{false};
  std::atomic<bool> eof_{false};
  std::atomic<bool> finished_{false};
  std::atomic<bool> failed_{false};
  Uint64 t0_ = 0;
  Uint64 holdStart_ = 0;
  int lateFrames_ = 0;

  SDL_Texture* tex_ = nullptr;
  int texW_ = 0, texH_ = 0;
  bool texDirty_ = true;   // front_ 变了才重传纹理（60fps 下省一半 1.2MB 上传）
  std::string lastError_;
  std::string path_;
};

}  // namespace tzh
