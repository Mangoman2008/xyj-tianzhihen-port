#pragma once

// GENERATED from tools/data/map_gotos.json（脚本 op 0x1B 解析所得）

namespace tzh {

struct MapGoto { int from; int to; int gx; int gy; };

static const MapGoto kMapGotos[] = {
    {91, 67, 66, 45},
    {97, 81, 3, 33},
    {103, 66, 30, 29},
    {103, 83, 68, 46},
    {182, 151, 35, 61},
    {192, 154, 28, 17},
    {198, 137, 25, 21},
    {198, 156, 11, 25},
    {200, 156, 7, 25},
    {202, 166, 44, 34},
    {278, 213, 30, 24},
    {291, 180, 10, 17},
    {292, 149, 10, 25},
    {295, 154, 29, 23},
    {328, 211, 15, 24},
    {328, 230, 17, 35},
    {377, 213, 18, 16},
    {417, 208, 39, 56},
    {438, 430, 27, 13},
    {452, 283, 53, 32},
    {452, 412, 8, 42},
    {503, 283, 53, 32},
    {503, 412, 8, 42},
};
static const int kMapGotoCount = 23;

inline const MapGoto* FirstGotoFor(int mapId) {
  for (int i = 0; i < kMapGotoCount; ++i) {
    if (kMapGotos[i].from == mapId) return &kMapGotos[i];
  }
  return nullptr;
}

}  // namespace tzh
