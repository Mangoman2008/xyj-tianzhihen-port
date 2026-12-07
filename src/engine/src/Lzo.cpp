#include "Lzo.h"

#include "minilzo.h"

namespace tzh {

bool LzoInit() {
  return lzo_init() == LZO_E_OK;
}

bool LzoDecompress(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstCap, size_t* outLen) {
  if (src == nullptr || dst == nullptr) {
    return false;
  }
  lzo_uint dstLen = static_cast<lzo_uint>(dstCap);
  const int rc = lzo1x_decompress_safe(reinterpret_cast<const lzo_bytep>(src),
                                       static_cast<lzo_uint>(srcLen),
                                       reinterpret_cast<lzo_bytep>(dst),
                                       &dstLen, nullptr);
  // Trailing padding after the end marker is benign (lzokay tolerates it,
  // minilzo reports LZO_E_INPUT_NOT_CONSUMED for such streams).
  if (rc != LZO_E_OK && rc != LZO_E_INPUT_NOT_CONSUMED) {
    return false;
  }
  if (outLen != nullptr) {
    *outLen = static_cast<size_t>(dstLen);
  }
  return true;
}

}  // namespace tzh
