#include "MusicPlayer.h"

#include <SDL3/SDL.h>

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#include <algorithm>
#include <cstdio>

namespace tzh {
namespace {

constexpr int kAheadBytes = 512 * 1024;  // decoded PCM target queued (~3 s)
constexpr int kChunkBytes = 128 * 1024;  // decode batch per Update()

}  // namespace

struct MusicPlayer::Impl {
  mp3dec_t dec;
};

MusicPlayer::~MusicPlayer() {
  Stop();
}

bool MusicPlayer::Play(const std::string& mp3Path, float volume, bool loop) {
  Stop();
  volume_ = volume;
  loop_ = loop;
  paused_ = false;
  ended_ = false;
  atEof_ = false;
  fedBytes_ = 0.0;
  fadeTotalMs_ = 0;
  fadeFromGain_ = volume;
  hz_ = 0;
  channels_ = 0;

  SDL_IOStream* io = SDL_IOFromFile(mp3Path.c_str(), "rb");
  if (io == nullptr) {
    SDL_Log("music: cannot open %s (%s)", mp3Path.c_str(), SDL_GetError());
    return false;
  }
  const Sint64 size = SDL_GetIOSize(io);
  if (size <= 0) {
    SDL_Log("music: empty or unreadable %s", mp3Path.c_str());
    SDL_CloseIO(io);
    return false;
  }
  fileData_.resize(static_cast<size_t>(size));
  size_t got = 0;
  while (got < fileData_.size()) {
    const size_t n = SDL_ReadIO(io, fileData_.data() + got, fileData_.size() - got);
    if (n == 0) {
      break;
    }
    got += n;
  }
  SDL_CloseIO(io);
  if (got == 0) {
    SDL_Log("music: read failed %s", mp3Path.c_str());
    fileData_.clear();
    fileData_.shrink_to_fit();
    return false;
  }
  fileData_.resize(got);

  impl_ = new Impl();
  mp3dec_init(&impl_->dec);

  // Decode the first valid frame to learn the stream format before opening
  // the audio device, so no mid-stream format change is ever needed.
  int channels = 0;
  int hz = 0;
  size_t firstPos = 0;
  short firstPcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
  int firstSamples = 0;
  while (readPos_ < fileData_.size()) {
    mp3dec_frame_info_t info;
    const int samples = mp3dec_decode_frame(&impl_->dec, fileData_.data() + readPos_,
                                            static_cast<int>(fileData_.size() - readPos_),
                                            firstPcm, &info);
    if (info.frame_bytes > 0) {
      readPos_ += static_cast<size_t>(info.frame_bytes);
    }
    if (samples > 0 && info.channels > 0 && info.hz > 0) {
      channels = info.channels;
      hz = info.hz;
      firstSamples = samples;
      firstPos = readPos_ - static_cast<size_t>(info.frame_bytes);
      break;
    }
    if (info.frame_bytes == 0) {
      readPos_++;  // resync one byte at a time on garbage
    }
  }
  if (channels == 0 || hz == 0) {
    SDL_Log("music: no decodable mp3 frames in %s", mp3Path.c_str());
    Stop();
    return false;
  }
  hz_ = hz;
  channels_ = channels;

  SDL_AudioSpec desired;
  SDL_zero(desired);
  desired.format = SDL_AUDIO_S16;
  desired.channels = channels;
  desired.freq = hz;
  stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired, nullptr,
                                      nullptr);
  if (stream_ == nullptr) {
    SDL_Log("music: open audio device failed (%s)", SDL_GetError());
    Stop();
    return false;
  }
  trackName_ = mp3Path;
  failed_ = false;
  SDL_SetAudioStreamGain(stream_, volume_);
  if (!SDL_ResumeAudioStreamDevice(stream_)) {
    SDL_Log("music: resume failed (%s)", SDL_GetError());
  }
  if (firstSamples > 0) {
    const int firstBytes = firstSamples * channels * static_cast<int>(sizeof(short));
    if (SDL_PutAudioStreamData(stream_, firstPcm, firstBytes)) {
      fedBytes_ += firstBytes;
    }
  }
  (void)firstPos;
  DecodeMore(kAheadBytes);
  SDL_Log("music: playing %s (%d Hz, %d ch, %.1f KB)", trackName_.c_str(), hz, channels,
          fileData_.size() / 1024.0);
  return true;
}

void MusicPlayer::Stop() {
  if (stream_ != nullptr) {
    SDL_DestroyAudioStream(stream_);  // also closes the device
    stream_ = nullptr;
  }
  fileData_.clear();
  fileData_.shrink_to_fit();
  readPos_ = 0;
  delete impl_;
  impl_ = nullptr;
  trackName_.clear();
  paused_ = false;
  pausedByGain_ = false;
  ended_ = false;
  atEof_ = false;
  failed_ = false;
  fedBytes_ = 0.0;
  hz_ = 0;
  channels_ = 0;
  fadeTotalMs_ = 0;
}

// Pause suspends the logical audio device: SDL3's mixer stops pulling PCM from
// this stream (SDL_audio.c: paused logical devices are skipped), so readPos_,
// the queue and PositionSeconds() all stay exactly where they were. That is
// implemented in the platform-independent mixer, not in the OHAudio backend,
// so it is not OHOS-specific.
// Fallback: if the device-level pause ever fails (unbound stream), mute the
// stream gain instead. Audio goes silent, but the device keeps draining the
// ~3 s queue, so the position drifts forward until Resume().
bool MusicPlayer::Pause() {
  if (stream_ == nullptr) {
    return false;
  }
  if (paused_) {
    return true;
  }
  if (SDL_PauseAudioStreamDevice(stream_)) {
    paused_ = true;
    pausedByGain_ = false;
    return true;
  }
  SDL_Log("music: device pause failed (%s), falling back to gain 0", SDL_GetError());
  SDL_SetAudioStreamGain(stream_, 0.0f);
  paused_ = true;
  pausedByGain_ = true;
  return true;
}

bool MusicPlayer::Resume() {
  if (stream_ == nullptr) {
    return false;
  }
  if (!paused_) {
    return true;
  }
  if (pausedByGain_) {
    pausedByGain_ = false;
    paused_ = false;
    SDL_SetAudioStreamGain(stream_, volume_);
    return true;
  }
  if (!SDL_ResumeAudioStreamDevice(stream_)) {
    SDL_Log("music: resume failed (%s)", SDL_GetError());
    return false;
  }
  paused_ = false;
  return true;
}

double MusicPlayer::PositionSeconds() const {
  if (stream_ == nullptr) {
    return 0.0;
  }
  const double bytesPerSec =
      static_cast<double>(hz_) * static_cast<double>(channels_) * sizeof(short);
  if (bytesPerSec <= 0.0) {
    return 0.0;
  }
  const int queued = SDL_GetAudioStreamQueued(stream_);
  double played = fedBytes_ - static_cast<double>(queued > 0 ? queued : 0);
  if (played < 0.0) {
    played = 0.0;
  }
  return played / bytesPerSec;
}

void MusicPlayer::StopFade(int ms) {
  if (stream_ == nullptr) {
    return;
  }
  if (ms <= 0) {
    Stop();
    return;
  }
  fadeStartTicks_ = SDL_GetTicks();
  fadeTotalMs_ = ms;
  fadeFromGain_ = volume_;
}

void MusicPlayer::StepFade() {
  if (stream_ == nullptr || fadeTotalMs_ <= 0) {
    return;
  }
  const Uint64 now = SDL_GetTicks();
  const int elapsed = static_cast<int>(now - fadeStartTicks_);
  if (elapsed >= fadeTotalMs_) {
    Stop();
    return;
  }
  const float t = static_cast<float>(elapsed) / static_cast<float>(fadeTotalMs_);
  SDL_SetAudioStreamGain(stream_, fadeFromGain_ * (1.0f - t));
}

void MusicPlayer::SetVolume(float volume) {
  volume_ = std::min(std::max(volume, 0.0f), 1.0f);
  if (stream_ != nullptr && fadeTotalMs_ <= 0 && !pausedByGain_) {
    SDL_SetAudioStreamGain(stream_, volume_);
  }
}

bool MusicPlayer::DecodeMore(int maxBytes) {
  if (stream_ == nullptr || impl_ == nullptr || fileData_.empty()) {
    return false;
  }
  short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
  int decoded = 0;
  while (decoded < maxBytes) {
    if (readPos_ >= fileData_.size()) {
      if (!loop_) {
        atEof_ = true;
        break;
      }
      mp3dec_init(&impl_->dec);
      readPos_ = 0;
      atEof_ = false;
    }
    mp3dec_frame_info_t info;
    const int samples = mp3dec_decode_frame(&impl_->dec, fileData_.data() + readPos_,
                                            static_cast<int>(fileData_.size() - readPos_),
                                            pcm, &info);
    if (info.frame_bytes > 0) {
      readPos_ += static_cast<size_t>(info.frame_bytes);
    }
    if (samples > 0 && info.channels > 0 && info.hz > 0) {
      const int bytes = samples * info.channels * static_cast<int>(sizeof(short));
      if (!SDL_PutAudioStreamData(stream_, pcm, bytes)) {
        SDL_Log("music: put data failed (%s)", SDL_GetError());
        failed_ = true;
        return false;
      }
      fedBytes_ += bytes;
      decoded += bytes;
    } else if (info.frame_bytes == 0) {
      if (readPos_ < fileData_.size()) {
        readPos_++;  // resync on garbage
      } else if (!loop_) {
        atEof_ = true;
        break;
      }
    }
  }
  return decoded > 0;
}

void MusicPlayer::Update() {
  if (stream_ == nullptr || failed_) {
    return;
  }
  if (fadeTotalMs_ > 0) {
    StepFade();  // 淡出结束会 Stop()，stream_ 可能已置空
    if (stream_ == nullptr) {
      return;
    }
  }
  if (paused_ || ended_) {
    return;  // 暂停时不补数据：队列保持不动，Resume() 才能续播
  }
  const int queued = SDL_GetAudioStreamQueued(stream_);
  if (queued < kAheadBytes) {
    DecodeMore(kChunkBytes);
  }
  if (!loop_ && atEof_ && SDL_GetAudioStreamQueued(stream_) <= 0) {
    ended_ = true;
    SDL_Log("music: finished %s (%.2fs)", trackName_.c_str(), PositionSeconds());
  }
}

}  // namespace tzh
