#pragma once

#include <cstddef>
#include <cstdint>

namespace tzh {

// Initializes minilzo. Must be called once before LzoDecompress.
bool LzoInit();

// Decompresses a standard LZO1X stream produced by the game's sprite encoder.
// Returns false on malformed input or output buffer overflow.
bool LzoDecompress(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstCap, size_t* outLen);

}  // namespace tzh
