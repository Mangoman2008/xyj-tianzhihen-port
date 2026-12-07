#include "Engine.h"

#include "FontAtlas.h"
#include "Font8x8.h"
#include "GameDir.h"
#include "Lzo.h"
#include "MapScene.h"
#include "MapMusic.gen.h"
#include "MusicPlayer.h"
#include "TswFile.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace tzh {
namespace {

constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 720;
constexpr size_t kMaxPreviewSprites = 48;

struct SpriteView {
  SDL_Texture* texture = nullptr;
  std::string name;
  int width = 0;
  int height = 0;
};

std::string FormatCount(const char* label, size_t value) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%s: %zu", label, value);
  return std::string(buf);
}

void DestroySprites(std::vector<SpriteView>* sprites, SDL_Renderer* renderer) {
  (void)renderer;
  for (auto& s : *sprites) {
    if (s.texture != nullptr) {
      SDL_DestroyTexture(s.texture);
    }
  }
  sprites->clear();
}

bool LoadSpritePreviews(SDL_Renderer* renderer, const std::string& gameDir,
                        std::vector<SpriteView>* sprites) {
  const std::string tswPath = FindFileCi(gameDir, "all_sys.tsw");
  if (tswPath.empty()) {
    SDL_Log("all_sys.tsw not found under %s", gameDir.c_str());
    return false;
  }
  SDL_Log("loading tsw: %s", tswPath.c_str());
  TswFile tsw;
  if (!tsw.Load(tswPath)) {
    SDL_Log("tsw load failed: %s", tswPath.c_str());
    return false;
  }
  SDL_Log("tsw records: %zu", tsw.Records().size());
  size_t decoded = 0;
  size_t failed = 0;
  for (size_t i = 0; i < tsw.Records().size() && sprites->size() < kMaxPreviewSprites; ++i) {
    RgbaImage img;
    if (!tsw.DecodeFrame(i, 0, &img)) {
      ++failed;
      continue;
    }
    ++decoded;
    if (img.width == 0 || img.height == 0) {
      continue;
    }
    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_STATIC,
                                         static_cast<int>(img.width), static_cast<int>(img.height));
    if (tex == nullptr) {
      continue;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_UpdateTexture(tex, nullptr, img.pixels.data(), static_cast<int>(img.width) * 4);
    SpriteView view;
    view.texture = tex;
    view.name = tsw.Records()[i].name;
    view.width = static_cast<int>(img.width);
    view.height = static_cast<int>(img.height);
    sprites->push_back(view);
  }
  SDL_Log("tsw decode ok=%zu failed=%zu previewed=%zu", decoded, failed, sprites->size());
  return !sprites->empty();
}

}  // namespace

int Engine::Run(int argc, char** argv) {
  (void)argc;
  (void)argv;

  if (!LzoInit()) {
    SDL_Log("minilzo init failed");
    return 1;
  }
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    SDL_Log("SDL_Init failed: %s", SDL_GetError());
    return 1;
  }
  // Audio is optional: a device without a working audio backend still plays.
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    SDL_Log("audio subsystem init failed (%s) - continuing without sound", SDL_GetError());
  }

  SDL_Window* window = SDL_CreateWindow("TianZhiHen Engine", kWindowWidth, kWindowHeight,
                                        SDL_WINDOW_RESIZABLE);
  if (window == nullptr) {
    SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
  if (renderer == nullptr) {
    SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_SetRenderVSync(renderer, 1);
  // 1280x720 逻辑坐标自动缩放到任意 XComponent surface（平板/折叠屏）。
  SDL_SetRenderLogicalPresentation(renderer, kWindowWidth, kWindowHeight,
                                   SDL_LOGICAL_PRESENTATION_LETTERBOX);

  FontAtlas font;
  if (!font.Init(renderer)) {
    SDL_Log("font atlas init failed: %s", SDL_GetError());
  }

  const std::string gameDir = FindGameDir();
  SDL_Log("game dir resolved: %s", gameDir.empty() ? "(none)" : gameDir.c_str());

  MapScene mapScene;
  const bool mapOk = !gameDir.empty() && mapScene.Init(renderer, gameDir);

  // 原版 3 个通道组（1 = 场景 / 2 = 剧情 / 3 = 战斗）：各自一条 SDL 流。
  // 多个实例才有意义 —— 0x89「恢复场景 BGM」用 Resume() 续播，而不是从头 Play()
  // （证据：bgmfix_probe/REPORT.md §4.1）。
  MusicPlayer sceneBgm;
  MusicPlayer scriptBgm;
  MusicPlayer battleBgm;
  constexpr float kMusicVolume = 0.7f;
  int sceneTrackId = 0;   // 场景通道当前的名表下标（0 = 无 BGM）
  int scriptTrackId = 0;  // 剧情通道当前的名表下标（0 = 无）
  int lastMapId = -1;     // 上一帧看到的地图 id（进图换曲靠它触发）
  bool inBattle = false;  // 上一帧是否在战斗中（战斗曲进/出靠它触发）
  // 战斗前两个通道是不是本来就压着的（剧情覆盖时场景流是暂停的），战后就别乱放
  bool scenePausedBeforeBattle = false;
  bool scriptPausedBeforeBattle = false;
  // 过场电影（.bik）本版无声：播片期间把 1/2 通道压住，片尾按原状态恢复
  bool inMovie = false;
  bool moviePausedScene = false;
  bool moviePausedScript = false;

  // MapScene 只把脚本 0x72/0x89 翻译成请求，这里落到设备上。
  // 语义见 MapScene.h 的 BgmRequestKind 与 MERGE.md §3。
  auto applyBgmRequest = [&](const MapScene::BgmRequest& req) {
    switch (req.kind) {
      case MapScene::BgmRequestKind::kPlayTrack: {
        const char* file = MusicFileForTrack(req.trackId);  // 名表下标，不是地图 id
        sceneBgm.Pause();  // 剧情覆盖：压住场景流（不销毁，0x89 还要 Resume）
        scriptBgm.Stop();
        if (file == nullptr) {
          scriptTrackId = 0;
          SDL_Log("music: script track %d 不在名表 1..109 -> 静音", req.trackId);
          break;
        }
        if (scriptBgm.Play(gameDir + "/Music/" + file, kMusicVolume, true)) {
          scriptTrackId = req.trackId;
          mapScene.SetMusicLabel(file);
          SDL_Log("music: script track %d -> %s", req.trackId, file);
        }
        break;
      }
      case MapScene::BgmRequestKind::kStopAll:
        sceneBgm.Pause();  // 0x72 A==0 = 静音；场景流留着，0x89 还能 Resume
        scriptBgm.Stop();
        scriptTrackId = 0;
        mapScene.SetMusicLabel("");
        break;
      case MapScene::BgmRequestKind::kRestoreScene: {
        scriptBgm.Stop();
        scriptTrackId = 0;
        const char* file = MusicFileForTrack(req.trackId);
        if (req.trackId <= 0 || file == nullptr) {
          sceneBgm.Stop();  // 该地图没有 BGM 条目 = 静音（原版没有兜底曲）
          sceneTrackId = 0;
          mapScene.SetMusicLabel("");
          break;
        }
        if (sceneBgm.Playing() && req.trackId == sceneTrackId) {
          // 同曲早退（原版 0x40D1DF）：不重播，只把压住的流放出来
          sceneBgm.Resume();
          mapScene.SetMusicLabel(file);
          break;
        }
        if (sceneBgm.Play(gameDir + "/Music/" + file, kMusicVolume, true)) {
          sceneTrackId = req.trackId;
          mapScene.SetMusicLabel(file);
          SDL_Log("music: map scene track %d -> %s", req.trackId, file);
        }
        break;
      }
      case MapScene::BgmRequestKind::kNone:
        break;
    }
  };

  std::vector<SpriteView> sprites;
  std::string statusLine = "game resources not found - run the launcher first";
  if (!gameDir.empty()) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "game dir: %s", gameDir.c_str());
    statusLine = buf;
    if (!mapOk && !LoadSpritePreviews(renderer, gameDir, &sprites)) {
      statusLine += "  (all_sys.tsw not loaded)";
    }
  }
  SDL_Log("engine ready: mapScene=%d sprites=%zu status=%s", mapOk ? 1 : 0, sprites.size(),
          statusLine.c_str());

  int presentFails = 0;
  void *lastNativeWindow = nullptr;
  bool nativeWindowSeen = false;
  bool rebuildRenderer = false;
  Uint32 lastTicks = SDL_GetTicks();
  bool quit = false;
  while (!quit) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_EXPOSED) {
        // 鸿蒙后端只在 Surface 变化时发 RESIZED。Surface 换了但 SDL 不重建 swapchain，
        // 所以这里标记一下，本帧结束后重建 renderer + 重载纹理。
        rebuildRenderer = true;
      }
      if (event.type == SDL_EVENT_QUIT) {
        quit = true;
      } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Q &&
                 (event.key.mod & SDL_KMOD_CTRL) != 0) {
        quit = true;  // Ctrl+Q 退出（原版 Esc 是「返回」，不能用来退游戏）
      }
      if (mapOk) {
        mapScene.HandleEvent(event);
      }
    }

    const Uint32 now = SDL_GetTicks();
    Uint32 dt = now - lastTicks;
    lastTicks = now;
    if (dt > 100) {
      dt = 100;
    }

    if (rebuildRenderer) {
      rebuildRenderer = false;
      SDL_Log("engine: window resized/surface changed, recreating window+renderer");
      // 光重建 renderer 不够：SDL 的窗口绑定着旧的 native window/surface，
      // 所以连窗口一起重建，新窗口才会绑到系统刚给的新 Surface 上。
      mapScene.ForgetTextures();
      font.ForgetTexture();
      SDL_DestroyRenderer(renderer);
      SDL_DestroyWindow(window);
      window = SDL_CreateWindow("TianZhiHen Engine", kWindowWidth, kWindowHeight,
                                SDL_WINDOW_RESIZABLE);
      renderer = window != nullptr ? SDL_CreateRenderer(window, nullptr) : nullptr;
      if (renderer != nullptr) {
        SDL_SetRenderLogicalPresentation(renderer, kWindowWidth, kWindowHeight,
                                         SDL_LOGICAL_PRESENTATION_LETTERBOX);
        font.Rebuild(renderer);
        if (mapOk) {
          mapScene.ReloadAfterRendererChange(renderer, gameDir);
        }
        presentFails = 0;
        SDL_Log("engine: window+renderer recreated ok");
      } else {
        SDL_Log("engine: window/renderer recreate failed (%s)", SDL_GetError());
      }
    }
    SDL_SetRenderDrawColor(renderer, 16, 14, 12, 255);
    SDL_RenderClear(renderer);

    if (mapOk) {
      mapScene.Update(dt);
      mapScene.Draw(renderer, font);
      // 1) 脚本 0x72 / 0x89 排下的请求
      MapScene::BgmRequest bgmReq;
      bool bgmTouched = false;   // 本帧脚本有没有动过 BGM（决定片尾要不要 Resume）
      while (mapScene.TakeBgmRequest(&bgmReq)) {
        bgmTouched = true;
        applyBgmRequest(bgmReq);
      }

      // 2) 进图换曲：原版唯一调用 play_music 的是地图加载（0x40C902，参数 = 地图 id）。
      //    MapId 只在 LoadMapById 成功时才变；同图重进不重播（0x40D1DF 同曲早退）。
      const int curMap = mapScene.MapId();
      if (curMap != lastMapId) {
        lastMapId = curMap;
        MapScene::BgmRequest mapReq;
        mapReq.kind = MapScene::BgmRequestKind::kRestoreScene;
        mapReq.trackId = MapBgmTrackIdFor(curMap);  // 0 = 该图没有条目 = 静音
        applyBgmRequest(mapReq);
      }

      // 3) 战斗曲：原版只有通道 3 上的一条流，字面量 music\Battle01.mp3（0x4BF2E8）。
      //    选择依据 UNKNOWN —— 不要按 BOSS 名推断 Boss_*/Battle02。
      const bool curInBattle = mapScene.BattleActive();
      if (curInBattle != inBattle) {
        inBattle = curInBattle;
        if (curInBattle) {
          scenePausedBeforeBattle = sceneBgm.Paused();    // 剧情覆盖时本来就是 true
          scriptPausedBeforeBattle = scriptBgm.Paused();
          sceneBgm.Pause();   // 战斗曲盖住场景/剧情通道：都只暂停，原位可续
          scriptBgm.Pause();
          if (battleBgm.Play(gameDir + "/Music/Battle01.mp3", kMusicVolume, true)) {
            mapScene.SetMusicLabel("Battle01.mp3");
          }
        } else {
          battleBgm.Stop();  // 出战斗：停通道 3，只把「战斗前本来在放」的通道放出来
          if (!scenePausedBeforeBattle) {
            sceneBgm.Resume();
          }
          if (!scriptPausedBeforeBattle) {
            scriptBgm.Resume();
          }
          const char* file =
              MusicFileForTrack(scriptBgm.Playing() ? scriptTrackId : sceneTrackId);
          mapScene.SetMusicLabel(file != nullptr ? file : "");
        }
      }

      // 4) 过场电影（.bik）：BinkPlayer 本版明确不出声（音频包直接丢），
      //    所以播片期间把 1/2 通道压住，片尾按原状态恢复；战斗通道不碰。
      const bool movieNow = mapScene.MovieActive();
      if (movieNow != inMovie) {
        inMovie = movieNow;
        if (movieNow) {
          moviePausedScene = sceneBgm.Paused();
          moviePausedScript = scriptBgm.Paused();
          sceneBgm.Pause();
          scriptBgm.Pause();
          SDL_Log("music: 过场电影开始，BGM 暂停（本版 .bik 无声）");
        } else {
          // 片尾同一帧里脚本可能已经自己换了曲（0xC4 后的 0x89/0x72）：
          // 那种情况按脚本的请求来，别拿片前的暂停状态把通道又放出来。
          if (!bgmTouched) {
            if (!inBattle && !moviePausedScene) {
              sceneBgm.Resume();
            }
            if (!inBattle && !moviePausedScript) {
              scriptBgm.Resume();
            }
          }
          SDL_Log("music: 过场电影结束，BGM 恢复");
        }
      }
    } else {
      font.DrawText(renderer, 24, 20, 3, "TianZhiHen (SWD3E) engine skeleton");
      font.DrawText(renderer, 24, 64, 1, statusLine);
      font.DrawText(renderer, 24, 80, 1,
                    FormatCount("sprites decoded", sprites.size()) + "  (all_sys.tsw frame 0)");
      font.DrawText(renderer, 24, 96, 1, "Esc: quit");

      if (!sprites.empty()) {
        int i = 0;
        for (const auto& s : sprites) {
          const int cell = 96;
          const int margin = 8;
          const int cols = std::max(1, (kWindowWidth - 48) / cell);
          const int col = i % cols;
          const int row = i / cols;
          const int cellX = 24 + col * cell;
          const int cellY = 130 + row * cell;
          if (cellY + cell > kWindowHeight) {
            break;
          }
          float scale = 1.0f;
          if (s.width > 0 && s.height > 0) {
            scale = std::min(static_cast<float>(cell - margin * 2) / s.width,
                             static_cast<float>(cell - margin * 2) / s.height);
            scale = std::min(scale, 2.0f);
          }
          SDL_FRect dst{static_cast<float>(cellX + margin),
                        static_cast<float>(cellY + margin),
                        s.width * scale, s.height * scale};
          SDL_RenderTexture(renderer, s.texture, nullptr, &dst);
          ++i;
        }
      }
    }


    sceneBgm.Update();
    scriptBgm.Update();
    battleBgm.Update();

    // Surface 失效后 SDL 鸿蒙后端不会重建 swapchain → present 会一直失败。
    // 连续失败就重建 renderer 并重载纹理，随后补画一帧，避免恢复后仍是旧画面。
    if (!SDL_RenderPresent(renderer)) {
      ++presentFails;
      if (presentFails >= 30) {
        presentFails = 0;
        SDL_Log("engine: present failing (%s), recreating renderer", SDL_GetError());
        SDL_DestroyRenderer(renderer);
        renderer = SDL_CreateRenderer(window, nullptr);
        if (renderer != nullptr) {
          font.Rebuild(renderer);
          if (mapOk) {
            mapScene.ReloadAfterRendererChange(renderer, gameDir);
          }
        }
        SDL_Log("engine: renderer recreated (%s)",
                renderer != nullptr ? "ok" : SDL_GetError());
      }
    } else {
      presentFails = 0;
    }
  }

  sceneBgm.Stop();
  scriptBgm.Stop();
  battleBgm.Stop();
  mapScene.Destroy();
  DestroySprites(&sprites, renderer);
  font.Destroy();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}

}  // namespace tzh
