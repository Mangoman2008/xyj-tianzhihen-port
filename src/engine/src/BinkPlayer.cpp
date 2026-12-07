// BinkPlayer.cpp —— `.bik`（Bink 1）播放器实现。FFmpeg 7.1 C API + 1 个解码线程。
//
// 所有 FFmpeg 调用都集中在本文件；头文件里只有前向声明。
// 关键约定（与 BinkPlayer.h 的注释一致，改动前先读）：
//   * SDL_Texture 只在主线程碰；解码线程只写 scratch_。
//   * 发布一帧要等主线程取走上一帧（1 帧流控），所以解码不会无限囤帧。
//   * 音频包读出来就丢（本版无声），但不 unref 会导致 demuxer 包序错乱。
//   * 时间轴用绝对时钟 + AVStream 的 fps，不做 dt 累加。

#include "BinkPlayer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace tzh {
namespace {

// 片尾最后一帧的保持时间：太短会黑闪一帧，太长会让"脚本等片"多等。
constexpr Uint64 kTailHoldMs = 200;

const char* AvErr(int err) {
  static thread_local char buf[AV_ERROR_MAX_STRING_SIZE];
  av_strerror(err, buf, sizeof(buf));
  return buf;
}

}  // namespace

BinkPlayer::~BinkPlayer() {
  Stop();
  ForgetTexture();
}

// ---------------------------------------------------------------------------
// Load / Play / Stop
// ---------------------------------------------------------------------------
bool BinkPlayer::Load(const std::string& path) {
  // 先彻底收掉上一次（幂等）：Load 可以连续调用换片。
  Stop();
  path_ = path;
  ResetPlaybackState();
  lastError_.clear();

  int ret = avformat_open_input(&fmt_, path.c_str(), nullptr, nullptr);
  if (ret < 0) {
    lastError_ = std::string("avformat_open_input: ") + AvErr(ret);
    SDL_Log("bink: 打开失败 %s (%s)", path.c_str(), lastError_.c_str());
    CloseAll();
    return false;
  }
  ret = avformat_find_stream_info(fmt_, nullptr);
  if (ret < 0) {
    lastError_ = std::string("avformat_find_stream_info: ") + AvErr(ret);
    SDL_Log("bink: 读流信息失败 %s (%s)", path.c_str(), lastError_.c_str());
    CloseAll();
    return false;
  }

  const int vs = av_find_best_stream(fmt_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vs < 0) {
    lastError_ = "no video stream";
    SDL_Log("bink: %s 没有视频流", path.c_str());
    CloseAll();
    return false;
  }
  videoStream_ = vs;
  hasAudio_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;

  AVStream* st = fmt_->streams[vs];
  if (st->codecpar->codec_id != AV_CODEC_ID_BINKVIDEO) {
    // 12 个文件实测都是 Bink 1。撞到这里说明拿到了别的编码（比如误放的 mp4），
    // 与其用 binkvideo 硬解出花屏，不如直接失败。
    lastError_ = "stream is not binkvideo";
    SDL_Log("bink: %s 不是 Bink 1 视频流 (codec_id=%d)", path.c_str(),
            static_cast<int>(st->codecpar->codec_id));
    CloseAll();
    return false;
  }

  if (!OpenDecoder()) {
    CloseAll();
    return false;
  }

  // 帧率：不要写死 30。bink demuxer 用 avpriv_set_pts_info(vst, 64, fps_den, fps_num)，
  // 所以 time_base = {1,30}，pts 单位就是"帧"。
  AVRational fr = av_guess_frame_rate(fmt_, st, nullptr);
  if (fr.num > 0 && fr.den > 0) {
    fpsNum_ = fr.num;
    fpsDen_ = fr.den;
  }
  // 帧数：bink demuxer 把 vst->duration 设成头里的帧数（12/12 实测与索引表一致）。
  frameCount_ = st->duration > 0 ? static_cast<int>(st->duration) : 0;

  w_ = dec_->width;
  h_ = dec_->height;
  if (w_ <= 0 || h_ <= 0) {
    lastError_ = "decoder reported no frame size";
    CloseAll();
    return false;
  }

  const size_t bytes = static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4;
  scratch_.assign(bytes, 0);
  ready_.assign(bytes, 0);
  front_.assign(bytes, 0);
  texDirty_ = true;

  SDL_Log("bink: %s %dx%d frames=%d fps=%d/%d audio=%d ffmpeg=%s", path.c_str(), w_, h_,
          frameCount_, fpsNum_, fpsDen_, hasAudio_ ? 1 : 0, av_version_info());
  return true;
}

bool BinkPlayer::OpenDecoder() {
  // 先按名字找，便于日志/验证脚本对同一件事下断言；名字必须是 "binkvideo"。
  const AVCodec* codec = avcodec_find_decoder_by_name("binkvideo");
  if (codec == nullptr) {
    lastError_ = "avcodec_find_decoder_by_name(\"binkvideo\") == nullptr";
    SDL_Log("bink: libavcodec 里没有 binkvideo 解码器（打包的 .so 不对？）");
    return false;
  }
  AVStream* st = fmt_->streams[videoStream_];
  dec_ = avcodec_alloc_context3(codec);
  if (dec_ == nullptr) {
    lastError_ = "avcodec_alloc_context3 failed";
    return false;
  }
  int ret = avcodec_parameters_to_context(dec_, st->codecpar);
  if (ret < 0) {
    lastError_ = std::string("avcodec_parameters_to_context: ") + AvErr(ret);
    return false;
  }
  dec_->pkt_timebase = st->time_base;
  // binkvideo 的 capabilities 只有 AV_CODEC_CAP_DR1（没有 frame threads），
  // 显式 1 线程：解码发生在我们的解码线程里，延迟最低。
  dec_->thread_count = 1;
  ret = avcodec_open2(dec_, codec, nullptr);
  if (ret < 0) {
    lastError_ = std::string("avcodec_open2: ") + AvErr(ret);
    SDL_Log("bink: 打开解码器失败 (%s)", lastError_.c_str());
    return false;
  }
  frame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  if (frame_ == nullptr || pkt_ == nullptr) {
    lastError_ = "av_frame_alloc/av_packet_alloc failed";
    return false;
  }
  return true;
}

void BinkPlayer::Play(int startFrame) {
  if (dec_ == nullptr || fmt_ == nullptr) {
    SDL_Log("bink: Play() 前没有 Load()");
    return;
  }
  // 同一份打开的文件只支持播一次（播完解码器已在 EOF）。要重播请重新 Load()。
  StopThreadOnly();
  if (startFrame != 0) {
    SDL_Log("bink: startFrame=%d 忽略，从 0 播（Bink 1 整片只有第 0 帧是关键帧）", startFrame);
  }
  {
    std::lock_guard<std::mutex> lk(mu_);
    hasReady_ = false;
    readyIndex_ = -1;
    frontIndex_ = -1;
  }
  abort_.store(false);
  eof_.store(false);
  finished_.store(false);
  failed_.store(false);
  lateFrames_ = 0;
  audioPacketsDropped_ = 0;
  holdStart_ = 0;
  texDirty_ = true;
  t0_ = SDL_GetTicks();
  playing_.store(true, std::memory_order_release);
  try {
    thread_ = std::thread(&BinkPlayer::DecodeMain, this);
  } catch (const std::exception& exc) {
    // 线程都起不来（内存/句柄耗尽）：不要 std::terminate 整个 App，退化成"片子播不了"
    playing_.store(false);
    failed_.store(true);
    lastError_ = std::string("std::thread: ") + exc.what();
    SDL_Log("bink: 起解码线程失败 (%s)", lastError_.c_str());
    return;
  }
  SDL_Log("bink: play %s (%d 帧 @ %d/%d fps)", path_.c_str(), frameCount_, fpsNum_, fpsDen_);
}

void BinkPlayer::Stop() {
  StopThreadOnly();
  CloseAll();
}

void BinkPlayer::StopThreadOnly() {
  abort_.store(true);
  cv_.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
  playing_.store(false, std::memory_order_release);
  std::lock_guard<std::mutex> lk(mu_);
  hasReady_ = false;
  readyIndex_ = -1;
}

void BinkPlayer::CloseAll() {
  if (sws_ != nullptr) {
    sws_freeContext(sws_);
    sws_ = nullptr;
  }
  if (frame_ != nullptr) {
    av_frame_free(&frame_);
  }
  if (pkt_ != nullptr) {
    av_packet_free(&pkt_);
  }
  if (dec_ != nullptr) {
    avcodec_free_context(&dec_);
  }
  if (fmt_ != nullptr) {
    avformat_close_input(&fmt_);
  }
  videoStream_ = -1;
}

void BinkPlayer::ResetPlaybackState() {
  w_ = 0;
  h_ = 0;
  fpsNum_ = 30;
  fpsDen_ = 1;
  frameCount_ = 0;
  hasAudio_ = false;
  scratch_.clear();
  ready_.clear();
  front_.clear();
  hasReady_ = false;
  readyIndex_ = -1;
  frontIndex_ = -1;
  nextIndex_ = 0;
  holdStart_ = 0;
  lateFrames_ = 0;
}

// ---------------------------------------------------------------------------
// 解码线程
// ---------------------------------------------------------------------------
void BinkPlayer::DecodeMain() {
  bool flushSent = false;
  for (;;) {
    if (abort_.load(std::memory_order_acquire)) {
      return;
    }

    // 1) 把解码器里已经出来的帧全部取走（一包可能出多帧，Bink 一般 1:1）
    bool drained = false;
    while (!drained) {
      const int ret = avcodec_receive_frame(dec_, frame_);
      if (ret == 0) {
        const int64_t idx = frame_->pts >= 0 ? frame_->pts : nextIndex_;
        nextIndex_ = idx + 1;
        if (!PublishFrame(frame_, idx)) {
          if (!abort_.load()) {
            failed_.store(true);
            SDL_Log("bink: 发布帧失败 idx=%lld (%s)", static_cast<long long>(idx),
                    lastError_.c_str());
          }
          eof_.store(true);
          return;
        }
        continue;
      }
      if (ret == AVERROR(EAGAIN)) {
        drained = true;
        break;
      }
      if (ret == AVERROR_EOF) {
        eof_.store(true);
        return;
      }
      lastError_ = std::string("avcodec_receive_frame: ") + AvErr(ret);
      failed_.store(true);
      eof_.store(true);
      return;
    }

    if (flushSent) {
      // 已经送过 flush 包，再 receive 只会是 EAGAIN/EOF；上面已经处理。
      eof_.store(true);
      return;
    }

    // 2) 读下一个包
    const int rret = av_read_frame(fmt_, pkt_);
    if (rret == AVERROR_EOF) {
      // 送 NULL 让解码器吐出最后几帧（Bink 1 一般没有 B 帧，但 flush 是标准动作）
      avcodec_send_packet(dec_, nullptr);
      flushSent = true;
      continue;
    }
    if (rret < 0) {
      lastError_ = std::string("av_read_frame: ") + AvErr(rret);
      failed_.store(true);
      eof_.store(true);
      return;
    }
    if (pkt_->stream_index != videoStream_) {
      // 本版不出声：音频包读出来直接丢。**必须 unref**，否则 demuxer 的
      // 帧索引/包序会错（bink demuxer 按 video_pts 推索引）。
      ++audioPacketsDropped_;
      av_packet_unref(pkt_);
      continue;
    }
    const int sret = avcodec_send_packet(dec_, pkt_);
    av_packet_unref(pkt_);
    if (sret < 0 && sret != AVERROR(EAGAIN)) {
      lastError_ = std::string("avcodec_send_packet: ") + AvErr(sret);
      failed_.store(true);
      eof_.store(true);
      return;
    }
  }
}

bool BinkPlayer::PublishFrame(const AVFrame* frame, int64_t index) {
  if (frame == nullptr || scratch_.empty()) {
    return false;
  }
  if (frame->width != w_ || frame->height != h_) {
    // Bink 1 不会在片中途换分辨率（12/12 实测 640x480）。真撞上就报错，
    // 不做"边走边重分配"——front_ 可能正在被主线程上传纹理。
    lastError_ = "frame size changed mid-stream";
    return false;
  }
  if (sws_ == nullptr) {
    sws_ = sws_getContext(frame->width, frame->height,
                          static_cast<AVPixelFormat>(frame->format), frame->width,
                          frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr,
                          nullptr);
    if (sws_ == nullptr) {
      lastError_ = "sws_getContext failed";
      return false;
    }
    SDL_Log("bink: sws %dx%d fmt=%d -> RGBA (stride=%d)", frame->width, frame->height,
            frame->format, w_ * 4);
  }
  // YUV420P/YUVA420P -> RGBA（字节序 R,G,B,A == SDL_PIXELFORMAT_ABGR8888，与 AniPlayer 一致）
  uint8_t* dst[4] = {scratch_.data(), nullptr, nullptr, nullptr};
  int dstLines[4] = {w_ * 4, 0, 0, 0};
  sws_scale(sws_, frame->data, frame->linesize, 0, frame->height, dst, dstLines);

  std::unique_lock<std::mutex> lk(mu_);
  // 1 帧流控：上一帧还没被主线程取走就等。Stop()/abort_ 会唤醒。
  cv_.wait(lk, [this] { return !hasReady_ || abort_.load(std::memory_order_acquire); });
  if (abort_.load(std::memory_order_acquire)) {
    return false;
  }
  // O(1) 交换像素所有权：scratch_ 拿到主线程刚释放的那块，主线程拿到刚解的这帧。
  // 解码线程此后**只写 scratch_**，绝不碰 front_。
  ready_.swap(scratch_);
  hasReady_ = true;
  readyIndex_ = index;
  cv_.notify_all();
  return true;
}

// ---------------------------------------------------------------------------
// 主线程：时钟推进 / 上屏
// ---------------------------------------------------------------------------
bool BinkPlayer::Update(uint32_t /*dtMs*/) {
  if (!playing_.load(std::memory_order_acquire)) {
    return false;
  }
  const Uint64 now = SDL_GetTicks();
  int64_t due = 0;
  if (fpsNum_ > 0 && fpsDen_ > 0) {
    due = static_cast<int64_t>(now - t0_) * fpsNum_ / (1000LL * fpsDen_);
  }

  bool updated = false;
  {
    std::unique_lock<std::mutex> lk(mu_);
    if (hasReady_ && readyIndex_ <= due) {
      front_.swap(ready_);
      frontIndex_ = readyIndex_;
      hasReady_ = false;
      readyIndex_ = -1;
      updated = true;
      if (due > frontIndex_) {
        // 解码跟不上 30fps 的累计落后（不是主动跳帧：我们只有一帧在手）
        lateFrames_ += static_cast<int>(due - frontIndex_);
      }
      cv_.notify_all();   // 放解码线程去解下一帧
    }
  }
  if (updated) {
    texDirty_ = true;
    return true;
  }

  // 解码已到 EOF 且手上没有新帧：最后一帧再保持 kTailHoldMs 然后收工
  if (eof_.load(std::memory_order_acquire)) {
    if (holdStart_ == 0) {
      holdStart_ = now;
    } else if (now - holdStart_ >= kTailHoldMs) {
      if (failed_.load()) {
        SDL_Log("bink: 播放中断 (%s)", lastError_.c_str());
      } else {
        SDL_Log("bink: 播完 %s 已显示 %lld 帧 落后 %d 帧", path_.c_str(),
                static_cast<long long>(frontIndex_ + 1), lateFrames_);
      }
      playing_.store(false, std::memory_order_release);
      finished_.store(!failed_.load(), std::memory_order_release);
    }
  }
  return false;
}

void BinkPlayer::Draw(SDL_Renderer* renderer, int viewW, int viewH) {
  if (renderer == nullptr || w_ <= 0 || h_ <= 0 || front_.empty()) {
    return;
  }
  if (tex_ == nullptr || texW_ != w_ || texH_ != h_) {
    ForgetTexture();
    tex_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                             SDL_TEXTUREACCESS_STREAMING, w_, h_);
    if (tex_ == nullptr) {
      lastError_ = std::string("SDL_CreateTexture: ") + SDL_GetError();
      return;
    }
    // 过场是不透明视频，不要混合（BLEND 会让黑边透出地图）
    SDL_SetTextureBlendMode(tex_, SDL_BLENDMODE_NONE);
    texW_ = w_;
    texH_ = h_;
    texDirty_ = true;
  }
  if (texDirty_) {
    if (!SDL_UpdateTexture(tex_, nullptr, front_.data(), w_ * 4)) {
      lastError_ = std::string("SDL_UpdateTexture: ") + SDL_GetError();
      return;
    }
    texDirty_ = false;
  }
  // 等比铺满高度、水平居中（与 AniPlayer::Draw 同一套 letterbox 规则）
  const float s = static_cast<float>(viewH) / static_cast<float>(h_);
  const float dw = static_cast<float>(w_) * s;
  SDL_FRect dst{(static_cast<float>(viewW) - dw) / 2.0f, 0.0f, dw,
                static_cast<float>(viewH)};
  SDL_RenderTexture(renderer, tex_, nullptr, &dst);
}

void BinkPlayer::ForgetTexture() {
  if (tex_ != nullptr) {
    SDL_DestroyTexture(tex_);
    tex_ = nullptr;
  }
  texW_ = 0;
  texH_ = 0;
  texDirty_ = true;
}

}  // namespace tzh
