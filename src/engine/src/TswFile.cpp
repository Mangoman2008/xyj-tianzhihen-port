#include "TswFile.h"

#include "Lzo.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace tzh {
namespace {

constexpr size_t kRecordSize = 44;
constexpr size_t kFileHeaderSize = 28;
constexpr size_t kFrameDescSize = 36;
constexpr uint16_t kMagicAbcd = 0xABCD;
constexpr uint16_t kSpriteMagic = 0xFFFF;
constexpr size_t kMaxRecords = 3000;

// Color keys the game treats as fully transparent.
bool IsTransparentKey(uint16_t c) {
  return c == 0x026B || c == 0x319F;
}

uint16_t ReadU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// RGB555 (r@10, g@5, b@0) to RGBA8888 bytes.
inline void Rgb555ToRgba(uint16_t c, uint8_t* out) {
  const uint8_t r5 = static_cast<uint8_t>((c >> 10) & 0x1F);
  const uint8_t g5 = static_cast<uint8_t>((c >> 5) & 0x1F);
  const uint8_t b5 = static_cast<uint8_t>(c & 0x1F);
  out[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
  out[1] = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
  out[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
  out[3] = 255;
}

// Name field is Big5 text; keep ASCII, hex-escape the rest (matches swd3e-utils).
std::string DecodeRecordName(const uint8_t* raw, size_t len) {
  size_t end = 0;
  while (end < len && raw[end] != 0) {
    ++end;
  }
  std::string s;
  s.reserve(end);
  size_t i = 0;
  char hex[8];
  while (i < end) {
    const uint8_t b = raw[i];
    if (b < 0x80) {
      s.push_back(static_cast<char>(b));
      ++i;
    } else if (i + 1 < end) {
      std::snprintf(hex, sizeof(hex), "%02X%02X", b, raw[i + 1]);
      s += hex;
      i += 2;
    } else {
      std::snprintf(hex, sizeof(hex), "%02X", b);
      s += hex;
      ++i;
    }
  }
  return s;
}

// RLE-compressed sprite payload: header (0xFFFF magic, w, h, bpp|flags)
// then per-row runs; 0xC000/0x8000 flag bits mark transparent runs.
bool DecodeRleSprite(const uint8_t* data, size_t len, const uint16_t* palette, size_t paletteLen,
                     RgbaImage* out) {
  if (len < 8) {
    return false;
  }
  const uint16_t magic = ReadU16(data);
  const uint32_t w = ReadU16(data + 2);
  const uint32_t h = ReadU16(data + 4);
  const uint16_t bppFlags = ReadU16(data + 6);
  const uint32_t bpp = bppFlags & 0x7FFF;

  if (magic != kSpriteMagic || w == 0 || h == 0 || w > 4096 || h > 4096) {
    return false;
  }

  out->width = w;
  out->height = h;
  out->pixels.assign(static_cast<size_t>(w) * h * 4, 0);

  uint8_t rgba[4];
  size_t pos = 8;
  uint32_t row = 0;
  while (pos + 1 < len && row < h) {
    const uint16_t rowSize = ReadU16(data + pos) & 0x7FFF;
    pos += 2;
    if (rowSize == 0) {
      break;
    }
    uint32_t col = 0;
    while (pos + 1 < len) {
      const uint16_t control = ReadU16(data + pos);
      pos += 2;
      if (control == 0) {
        break;
      }
      const uint32_t count = control & 0x3FFF;
      if ((control & 0xC000) != 0) {
        col += count;  // transparent run
      } else if (bpp == 8) {
        for (uint32_t k = 0; k < count; ++k) {
          if (pos >= len || col >= w) {
            break;
          }
          const size_t idx = data[pos];
          ++pos;
          if (idx < paletteLen) {
            const uint16_t c16 = palette[idx];
            if (!IsTransparentKey(c16)) {
              Rgb555ToRgba(c16, rgba);
              std::memcpy(&out->pixels[(static_cast<size_t>(row) * w + col) * 4], rgba, 4);
            }
          }
          ++col;
        }
      } else {
        for (uint32_t k = 0; k < count; ++k) {
          if (pos + 1 >= len || col >= w) {
            break;
          }
          const uint16_t c16 = ReadU16(data + pos);
          pos += 2;
          if (!IsTransparentKey(c16)) {
            Rgb555ToRgba(c16, rgba);
            std::memcpy(&out->pixels[(static_cast<size_t>(row) * w + col) * 4], rgba, 4);
          }
          ++col;
        }
      }
    }
    ++row;
  }
  return true;
}

}  // namespace

TswFile::~TswFile() {
  if (fp_ != nullptr) {
    std::fclose(fp_);
    fp_ = nullptr;
  }
}

bool TswFile::ReadAt(uint64_t off, void* dst, size_t n) const {
  if (fp_ == nullptr || dst == nullptr) {
    return false;
  }
  if (off > fileSize_ || n > fileSize_ - off) {
    return false;
  }
  if (std::fseek(fp_, static_cast<long>(off), SEEK_SET) != 0) {
    return false;
  }
  return std::fread(dst, 1, n, fp_) == n;
}

bool TswFile::Load(const std::string& path) {
  if (fp_ != nullptr) {
    std::fclose(fp_);
    fp_ = nullptr;
  }
  records_.clear();
  slotCount_ = 0;
  fileSize_ = 0;

  FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) {
    return false;
  }
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (size <= static_cast<long>(kFileHeaderSize)) {
    std::fclose(f);
    return false;
  }
  fileSize_ = static_cast<uint64_t>(size);

  // 只读 28 B 头。头里 +24 是 slot 数；不像旧实现那样靠文件大小扫 TOC。
  uint8_t header[kFileHeaderSize];
  if (std::fread(header, 1, sizeof(header), f) != sizeof(header)) {
    std::fclose(f);
    fileSize_ = 0;
    return false;
  }
  size_t slots = ReadU32(header + 24);
  const size_t maxSlots = static_cast<size_t>((fileSize_ - kFileHeaderSize) / kRecordSize);
  if (slots == 0 || slots > maxSlots) {
    slots = maxSlots;   // 头损坏/旧格式：退回按文件大小算，和旧行为一致
  }
  if (slots > kMaxRecords) {
    slots = kMaxRecords;
  }

  std::vector<uint8_t> toc(slots * kRecordSize);
  std::fseek(f, static_cast<long>(kFileHeaderSize), SEEK_SET);
  const size_t got = std::fread(toc.data(), 1, toc.size(), f);
  std::fclose(f);
  if (got != toc.size()) {
    fileSize_ = 0;
    return false;
  }

  fp_ = std::fopen(path.c_str(), "rb");
  if (fp_ == nullptr) {
    fileSize_ = 0;
    return false;
  }

  for (size_t i = 0; i < slots; ++i) {
    const uint8_t* raw = toc.data() + i * kRecordSize;
    const std::string name = DecodeRecordName(raw, 16);
    if (name.empty()) {
      ++slotCount_;
      continue;
    }
    TswRecord rec;
    rec.name = name;
    rec.dataSize = ReadU32(raw + 20);
    rec.dataOffset = ReadU32(raw + 24);
    rec.seq = ReadU32(raw + 28);
    rec.slotIndex = slotCount_;
    records_.push_back(std::move(rec));
    ++slotCount_;
  }
  return !records_.empty();
}

int TswFile::IndexBySeq(uint32_t seq) const {
  for (size_t i = 0; i < records_.size(); ++i) {
    if (records_[i].seq == seq) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool TswFile::ReadEntryInfo(size_t recordIndex, EntryInfo* out) const {
  if (recordIndex >= records_.size() || out == nullptr) {
    return false;
  }
  const TswRecord& rec = records_[recordIndex];
  out->dataOff = rec.dataOffset;
  uint8_t head[12];
  if (!ReadAt(out->dataOff, head, sizeof(head))) {
    return false;
  }
  if (ReadU16(head + 4) != kMagicAbcd) {
    return false;
  }
  out->frameCount = ReadU16(head + 6);
  out->bpp = ReadU16(head + 8);
  out->paletteLen = 0;
  uint64_t fdStart = out->dataOff + 12;
  if (out->bpp == 8) {
    uint8_t pal[512];
    if (!ReadAt(out->dataOff + 12, pal, sizeof(pal))) {
      return false;
    }
    for (size_t i = 0; i < 256; ++i) {
      out->palette[i] = ReadU16(pal + i * 2);
    }
    out->paletteLen = 256;
    fdStart += 512;
  }
  out->frameDescOff = fdStart;
  return true;
}

size_t TswFile::FrameCount(size_t recordIndex) const {
  EntryInfo info;
  if (!ReadEntryInfo(recordIndex, &info)) {
    return 0;
  }
  return info.frameCount;
}

bool TswFile::DecodeFrame(size_t recordIndex, size_t frameIndex, RgbaImage* outImage) const {
  if (outImage == nullptr) {
    return false;
  }
  EntryInfo info;
  if (!ReadEntryInfo(recordIndex, &info)) {
    return false;
  }
  if (frameIndex >= info.frameCount) {
    return false;
  }

  uint8_t desc[kFrameDescSize];
  if (!ReadAt(info.frameDescOff + frameIndex * kFrameDescSize, desc, sizeof(desc))) {
    return false;
  }
  const uint32_t compOffset = ReadU32(desc);
  const uint32_t compSize = ReadU32(desc + 4);
  const uint32_t decompSize = ReadU32(desc + 8);
  if (compSize == 0 || decompSize == 0) {
    return false;
  }
  const uint64_t absOff = info.dataOff + compOffset;
  frameBuf_.resize(compSize);
  if (!ReadAt(absOff, frameBuf_.data(), frameBuf_.size())) {
    return false;
  }

  decompBuf_.resize(decompSize);
  size_t decompLen = 0;
  if (!LzoDecompress(frameBuf_.data(), compSize, decompBuf_.data(), decompBuf_.size(),
                     &decompLen)) {
    return false;
  }
  return DecodeRleSprite(decompBuf_.data(), decompLen, info.palette, info.paletteLen, outImage);
}

}  // namespace tzh
