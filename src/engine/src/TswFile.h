#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tzh {

// Directory entry of a TSW/ACT archive.
// Layout (little endian), per swd3e-utils:
//   name[16] @0, data_size @20, data_offset @24, seq @28, extra[12] @32  (44 bytes)
struct TswRecord {
  std::string name;        // printable name; non-ASCII Big5 bytes hex-escaped
  uint32_t dataSize = 0;
  uint32_t dataOffset = 0;
  uint32_t seq = 0;
  size_t slotIndex = 0;
};

// 36-byte frame descriptor inside a sprite chunk.
struct TswFrameDesc {
  uint32_t compOffset = 0;
  uint32_t compSize = 0;
  uint32_t decompSize = 0;
  uint32_t flags = 0;
  int16_t width = 0;
  int16_t height = 0;
};

// Decoded sprite frame, RGBA8888 byte order (R, G, B, A per pixel).
struct RgbaImage {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> pixels;
};

// Read-only TSW archive with lazy sprite decoding.
//
// 2026-12-06（D03 流式）：Load() 不再把整个 .tsw 读进内存，只读 28 B 文件头 +
// 44*slotCount B 的 TOC；像素数据由 ReadAt() 按帧 seek 读取。语义（records_ 只收
// 有名字的槽、recordIndex == Records() 下标）保持不变，所有既有调用无需改动。
// 对象持有 FILE*，因此禁止拷贝；生命周期内单线程使用。
class TswFile {
 public:
  TswFile() = default;
  ~TswFile();
  TswFile(const TswFile&) = delete;
  TswFile& operator=(const TswFile&) = delete;

  bool Load(const std::string& path);

  const std::vector<TswRecord>& Records() const { return records_; }
  size_t SlotCount() const { return slotCount_; }

  // 文件总字节数（Load 成功后有效）。测试/边界检查用。
  uint64_t FileSize() const { return fileSize_; }

  // Index into Records() of the first record with the given seq, or -1.
  int IndexBySeq(uint32_t seq) const;

  // 该记录有多少帧（读 12 B 条目头；不是精灵/读失败返回 0）。
  size_t FrameCount(size_t recordIndex) const;

  // Decodes frame `frameIndex` of the record at `recordIndex`.
  // Returns false if the record is not a decodable sprite.
  bool DecodeFrame(size_t recordIndex, size_t frameIndex, RgbaImage* outImage) const;

  // 唯一碰磁盘的入口：从文件绝对偏移 off 读 n 字节。返回是否读满。
  bool ReadAt(uint64_t off, void* dst, size_t n) const;

 private:
  // 条目头 + 调色板 + 帧描述符定位结果（内部用，避免 DecodeFrame 重复 seek）。
  struct EntryInfo {
    uint64_t dataOff = 0;
    uint32_t frameCount = 0;
    uint16_t bpp = 0;
    uint64_t frameDescOff = 0;
    uint16_t palette[256] = {0};
    size_t paletteLen = 0;
  };
  bool ReadEntryInfo(size_t recordIndex, EntryInfo* out) const;

  FILE* fp_ = nullptr;
  uint64_t fileSize_ = 0;
  std::vector<TswRecord> records_;
  size_t slotCount_ = 0;

  // 单帧复用缓冲：避免每帧 malloc。mutable 因为 DecodeFrame 是 const。
  mutable std::vector<uint8_t> frameBuf_;   // 压缩帧数据
  mutable std::vector<uint8_t> decompBuf_;  // LZO 解压输出
};

}  // namespace tzh
