#pragma once

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tzh {

// Streaming MP3 background-music player: minimp3 decode -> SDL audio stream.
// Decoding runs ahead of playback inside Update(); the track loops when
// loop=true (the original AIL streams for map/script tracks do loop).
class MusicPlayer {
 public:
  MusicPlayer() = default;
  ~MusicPlayer();

  MusicPlayer(const MusicPlayer&) = delete;
  MusicPlayer& operator=(const MusicPlayer&) = delete;

  // Opens the default playback device and starts `mp3Path`.
  // loop=false plays the file once, then Finished() reports the end.
  bool Play(const std::string& mp3Path, float volume, bool loop = true);
  void Stop();

  // Pause/Resume keep the stream, decode cursor and queued PCM alive, so
  // Resume() continues at the exact sample where Pause() stopped. This is what
  // script 0x89 ("restore scene BGM") needs: the original handler re-applies
  // the channel parameters without re-registering a file.
  bool Pause();
  bool Resume();
  bool Paused() const { return paused_; }

  void Update();  // call once per frame; feeds decoded PCM into the stream
  void SetVolume(float volume);

  // Seconds of audio the device has actually consumed (still-queued PCM is
  // excluded). Looping tracks keep accumulating across repeats.
  double PositionSeconds() const;
  // True when the track was opened with loop=false and its PCM fully played.
  bool Finished() const { return !loop_ && ended_; }
  // Fade the gain to 0 over `ms`, then Stop(). ms <= 0 == Stop().
  void StopFade(int ms);

  bool Playing() const { return stream_ != nullptr; }
  const std::string& TrackName() const { return trackName_; }

 private:
  struct Impl;  // hides mp3dec_t from this header
  bool DecodeMore(int maxBytes);
  void StepFade();

  std::vector<uint8_t> fileData_;
  size_t readPos_ = 0;

  SDL_AudioStream* stream_ = nullptr;
  Impl* impl_ = nullptr;
  float volume_ = 1.0f;
  bool loop_ = true;
  bool failed_ = false;
  bool paused_ = false;
  bool pausedByGain_ = false;  // 设备级暂停失败时的退路：增益压 0（位置会走，见 .cpp）
  bool ended_ = false;
  bool atEof_ = false;     // decode cursor reached EOF; !loop_ waits for queue
  double fedBytes_ = 0.0;  // source-format bytes pushed into the stream
  int hz_ = 0;
  int channels_ = 0;
  Uint64 fadeStartTicks_ = 0;
  int fadeTotalMs_ = 0;
  float fadeFromGain_ = 1.0f;
  std::string trackName_;
};

}  // namespace tzh
